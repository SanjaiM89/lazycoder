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
#include <QLineEdit>
#include <QGraphicsOpacityEffect>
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
#include <QButtonGroup>
#include <climits>

namespace lazycoder {

namespace {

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

// Subtle macOS Finder-style two-tone vector folder icon harmonized with theme colors.
void paintMacFolderIcon(QPainter &p, const QRectF &box, bool open, bool current)
{
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);

  const Theme &t = theme();
  const bool dark = t.dark;

  // Current project gets the Everforest sage accent; others get a calm slate-sage tone.
  const QColor base = current
      ? (dark ? t.accent : t.primary)
      : (dark ? QColor(118, 134, 134) : QColor(132, 146, 144));
  const QColor back = base.darker(dark ? 130 : 114);
  const QColor frontTop = base.lighter(dark ? 110 : 107);
  const QColor frontBot = base.darker(dark ? 112 : 108);

  const qreal x = box.left();
  const qreal y = box.top();
  const qreal w = box.width();
  const qreal h = box.height();

  // Back plate with clean rounded Finder tab.
  const qreal tabW = w * 0.42;
  const qreal tabH = h * 0.22;
  const qreal backTopY = y + h * 0.08;
  const qreal bodyTopY = backTopY + tabH * 0.65;
  const qreal botY = y + h * 0.92;
  const qreal r = qMax<qreal>(1.5, w * 0.11);

  QPainterPath backPath;
  backPath.moveTo(x + r * 0.6, backTopY);
  backPath.lineTo(x + tabW - r * 0.85, backTopY);
  backPath.quadTo(x + tabW, backTopY, x + tabW + r * 0.65, bodyTopY);
  backPath.lineTo(x + w - r, bodyTopY);
  backPath.quadTo(x + w, bodyTopY, x + w, bodyTopY + r);
  backPath.lineTo(x + w, botY - r);
  backPath.quadTo(x + w, botY, x + w - r, botY);
  backPath.lineTo(x + r, botY);
  backPath.quadTo(x, botY, x, botY - r);
  backPath.lineTo(x, backTopY + r * 0.6);
  backPath.quadTo(x, backTopY, x + r * 0.6, backTopY);
  backPath.closeSubpath();

  p.setPen(Qt::NoPen);
  p.setBrush(back);
  p.drawPath(backPath);

  // Subtle paper sheet peek when expanded.
  if (open) {
    QRectF sheet(x + w * 0.15, bodyTopY + h * 0.04, w * 0.70, h * 0.30);
    p.setBrush(QColor(255, 255, 255, dark ? 145 : 225));
    p.drawRoundedRect(sheet, r * 0.5, r * 0.5);
  }

  // Front flap (slightly lowered & flared when open).
  const qreal frontTopY = open ? bodyTopY + h * 0.22 : bodyTopY + h * 0.12;
  QPainterPath frontPath;
  if (open) {
    const qreal flare = w * 0.045;
    frontPath.moveTo(x - flare + r, frontTopY);
    frontPath.lineTo(x + w + flare - r, frontTopY);
    frontPath.quadTo(x + w + flare, frontTopY, x + w + flare * 0.55, frontTopY + r);
    frontPath.lineTo(x + w, botY - r);
    frontPath.quadTo(x + w, botY, x + w - r, botY);
    frontPath.lineTo(x + r, botY);
    frontPath.quadTo(x, botY, x, botY - r);
    frontPath.lineTo(x - flare * 0.55, frontTopY + r);
    frontPath.quadTo(x - flare, frontTopY, x - flare + r, frontTopY);
  } else {
    frontPath.addRoundedRect(QRectF(x, frontTopY, w, botY - frontTopY), r, r);
  }
  frontPath.closeSubpath();

  QLinearGradient frontGrad(0, frontTopY, 0, botY);
  frontGrad.setColorAt(0.0, frontTop);
  frontGrad.setColorAt(1.0, frontBot);
  p.setBrush(frontGrad);
  p.drawPath(frontPath);

  // Faint soft top highlight edge (no thick white border).
  p.setPen(QPen(QColor(255, 255, 255, dark ? 38 : 95), 0.7));
  p.drawLine(QPointF(x + (open ? 0.0 : r * 0.8), frontTopY + 0.55),
             QPointF(x + w - (open ? 0.0 : r * 0.8), frontTopY + 0.55));

  p.restore();
}

class MacFolderIconWidget : public QWidget {
public:
  MacFolderIconWidget(bool open, bool current, QWidget *parent = nullptr)
      : QWidget(parent), open_(open), current_(current)
  {
    setFixedSize(16, 15);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    paintMacFolderIcon(p, QRectF(0.5, 1.0, width() - 1.0, height() - 2.0), open_, current_);
  }

private:
  bool open_ = false;
  bool current_ = false;
};

// Rounded Finder-style disclosure chevron widget.
class DisclosureChevron : public QWidget {
public:
  explicit DisclosureChevron(bool open, bool active, QWidget *parent = nullptr)
      : QWidget(parent), open_(open), active_(active)
  {
    setFixedSize(11, 12);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    p.translate(width() / 2.0, height() / 2.0);
    if (open_) p.rotate(90.0);

    QPainterPath chevron;
    chevron.moveTo(-1.7, -3.2);
    chevron.lineTo(1.7, 0.0);
    chevron.lineTo(-1.7, 3.2);

    QPen pen(active_ ? t.textSecondary : t.textMuted, 1.4, Qt::SolidLine,
             Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawPath(chevron);
  }

private:
  bool open_ = false;
  bool active_ = false;
};

// Quiet borderless item count on project folder headers (matches macOS Finder sidebar).
class CountLabel : public QWidget {
public:
  explicit CountLabel(int count, bool current, QWidget *parent = nullptr)
      : QWidget(parent), count_(count), current_(current)
  {
    setFixedHeight(18);
    setFont(uiFont(11, QFont::Normal));
    const int tw = QFontMetrics(font()).horizontalAdvance(QString::number(count_));
    setFixedWidth(qMax(16, tw + 6));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    p.setFont(font());
    p.setPen(current_ ? t.textSecondary : t.textMuted);
    p.drawText(rect().adjusted(0, 0, -2, 0), Qt::AlignRight | Qt::AlignVCenter,
               QString::number(count_));
  }

private:
  int count_ = 0;
  bool current_ = false;
};

// Small pin marker for pinned project folder headers.
class PinGlyph : public QWidget {
public:
  explicit PinGlyph(bool current, QWidget *parent = nullptr) : QWidget(parent), current_(current)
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
    paintIcon(p, QStringLiteral("pin"), QRectF(1, 1, 10, 10),
              current_ ? theme().accent : theme().textSecondary);
  }

private:
  bool current_ = false;
};

// Small status dot in the project group header (running / needs you /
// failed / unread, or a muted idle dot).
class ProjectStatusDot : public QWidget {
public:
  explicit ProjectStatusDot(TaskStatus status, QWidget *parent = nullptr)
      : QWidget(parent), status_(status)
  {
    setFixedSize(10, 10);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setObjectName(QStringLiteral("projectStatusDot"));
    setProperty("status", taskStatusKey(status));
    switch (status) {
    case TaskStatus::Running: setToolTip(QStringLiteral("Running")); break;
    case TaskStatus::NeedsApproval: setToolTip(QStringLiteral("Needs approval")); break;
    case TaskStatus::NeedsAnswer: setToolTip(QStringLiteral("Needs answer")); break;
    case TaskStatus::Failed: setToolTip(QStringLiteral("Failed")); break;
    case TaskStatus::Unread: setToolTip(QStringLiteral("Unread")); break;
    case TaskStatus::None: setToolTip(QStringLiteral("Idle")); break;
    }
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    QColor color = t.borderStrong;
    switch (status_) {
    case TaskStatus::Running: color = t.violet; break;
    case TaskStatus::NeedsApproval: color = t.warning; break;
    case TaskStatus::NeedsAnswer: color = t.info; break;
    case TaskStatus::Failed: color = t.danger; break;
    case TaskStatus::Unread: color = t.violet; break;
    case TaskStatus::None: color = t.alpha(t.borderStrong, 0.65); break;
    }
    if (status_ == TaskStatus::None) {
      p.setPen(QPen(color, 1.0));
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(QPointF(width() / 2.0, height() / 2.0), 2.4, 2.4);
      return;
    }
    if (status_ == TaskStatus::Running) {
      const qreal pulse = uiAnimationsEnabled() ? 0.45 + 0.35 * std::sin(QDateTime::currentMSecsSinceEpoch() / 240.0) : 0.6;
      p.setPen(Qt::NoPen);
      p.setBrush(t.alpha(color, 0.18 + 0.16 * pulse));
      p.drawEllipse(QPointF(width() / 2.0, height() / 2.0), 5.0, 5.0);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(QPointF(width() / 2.0, height() / 2.0), 2.8, 2.8);
  }

private:
  TaskStatus status_ = TaskStatus::None;
};

// Subtle hover action button revealed when hovering a project folder header.
class FolderPlusButton : public QAbstractButton {
public:
  explicit FolderPlusButton(const QString &iconName = QStringLiteral("plus"),
                            QWidget *parent = nullptr)
      : QAbstractButton(parent), icon_(iconName)
  {
    setFixedSize(24, 24);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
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
      p.setBrush(t.dark ? QColor(255, 255, 255, 22) : QColor(0, 0, 0, 14));
      p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 5.0, 5.0);
    }
    paintIcon(p, icon_, QRectF(4, 4, 12, 12), hot ? t.textPrimary : t.textTertiary);
  }

private:
  QString icon_;
};

// Clean Finder-style folder group container: completely flat when collapsed,
// barely-there borderless tinted surface only when expanded.
class ProjectFolderCard : public QWidget {
public:
  explicit ProjectFolderCard(bool current, bool expanded, QWidget *parent = nullptr)
      : QWidget(parent), current_(current), expanded_(expanded)
  {
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    if (!current_) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.0, 0.5, 0.0, -0.5);
    const QColor wash = t.alpha(t.violet, t.dark ? 0.14 : 0.08);
    if (!backdrop::surface(this, p, bounds, 8.0, backdrop::Level::Control)) {
      p.setPen(Qt::NoPen);
      p.setBrush(wash);
      p.drawRoundedRect(bounds, 8.0, 8.0);
    }
    // 2px violet bar on the left.
    p.setPen(Qt::NoPen);
    p.setBrush(t.violet);
    p.drawRoundedRect(QRectF(0, 4, 2, height() - 8), 1, 1);
  }

private:
  bool current_ = false;
  bool expanded_ = false;
};

class NavRow : public QAbstractButton {
public:
  NavRow(const QString &iconName, const QString &text, const QString &trailing = {}, QWidget *parent = nullptr)
      : QAbstractButton(parent), icon_(iconName), text_(text), trailing_(trailing)
  {
    // .nav-item: 30px tall, padding 0 8, radius 6, 12.5px label, 8px gap.
    setFixedHeight(30);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setToolTip(text);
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
    const bool selected = active_;
    if (hot || selected) {
      const bool glass = backdrop::surface(this, painter,
                                           QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6,
                                           backdrop::Level::Control);
      if (!glass) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(hot ? (t.dark ? t.fillSecondary : t.bgActive)
                            : t.alpha(t.accent, t.dark ? 0.18 : 0.12));
        painter.drawRoundedRect(rect(), 6, 6);
      }
    }
    paintIcon(painter, icon_, QRectF(8, (height() - 16) / 2.0, 16, 16),
              hot ? t.textSecondary : (selected ? t.textPrimary : t.textTertiary));
    paintText(painter, QRectF(24, 0, width() - 80, height()), text_, uiFont(13),
              hot ? t.textPrimary : (selected ? t.textPrimary : t.textSecondary));
    if (!trailing_.isEmpty()) {
      paintText(painter, QRectF(width() - 62, 0, 54, height()), trailing_, uiFont(10), t.textMuted,
                Qt::AlignVCenter | Qt::AlignRight);
    }
  }

private:
  QString icon_;
  QString text_;
  QString trailing_;
  bool active_ = false;
};

class WorkspaceRow : public QAbstractButton {
public:
  explicit WorkspaceRow(QWidget *parent = nullptr) : QAbstractButton(parent)
  {
    // DSH project row: one compact line, rounded hover fill, trailing actions
    // that replace the chevron while the pointer is on the row.
    setFixedHeight(34);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setToolTip(QStringLiteral("Switch workspace"));
  }
  void setWorkspace(const QString &path)
  {
    path_ = path;
    setToolTip(path.isEmpty() ? QStringLiteral("No workspace open") : path);
    update();
  }
  std::function<void()> onAdd;
  std::function<void()> onMenu;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool hot = underMouse() || isDown();
    const QRectF row = QRectF(rect()).adjusted(0.5, 1.0, -0.5, -1.0);
    if (hot) {
      if (backdrop::active()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 255, 255, 12));
        painter.drawRoundedRect(row, 8, 8);
      } else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgHover);
        painter.drawRoundedRect(row, 8, 8);
      }
    }
    const QString name = path_.isEmpty() ? QStringLiteral("Choose workspace")
                                         : QFileInfo(QDir::cleanPath(path_)).fileName();
    paintIcon(painter, QStringLiteral("folder"), QRectF(8, (height() - 15) / 2.0, 15, 15),
              path_.isEmpty() ? t.textTertiary : t.primary);
    paintText(painter, QRectF(30, 0, width() - 64, height()), name, uiFont(12, QFont::Medium),
              path_.isEmpty() ? t.textSecondary : t.textPrimary);
    if (hot) {
      // Hover actions: add a folder to the workspace list, then the menu.
      paintIcon(painter, QStringLiteral("plus"), QRectF(width() - 43, (height() - 12) / 2.0, 12, 12),
                t.textSecondary);
      paintIcon(painter, QStringLiteral("more"), QRectF(width() - 23, (height() - 13) / 2.0, 13, 13),
                t.textSecondary);
    } else {
      paintIcon(painter, QStringLiteral("chevron-down"), QRectF(width() - 20, (height() - 10) / 2.0, 10, 10),
                t.textTertiary);
    }
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    const qreal x = event->position().x();
    if (event->button() == Qt::LeftButton && x >= width() - 52) {
      if (x >= width() - 30) {
        if (onMenu) onMenu();
      } else if (onAdd) {
        onAdd();
      }
      event->accept();
      return;
    }
    QAbstractButton::mousePressEvent(event);
  }

private:
  QString path_;
};

class TaskRow : public QAbstractButton {
  // Q_OBJECT so findChildren<TaskRow*>() works for in-place row updates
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
    setFixedHeight(29);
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
    updateHeight();
    update();
  }
  int depth() const { return depth_; }
  // Tree nesting (Finder outline style): depth indents the row and draws
  // rounded elbow connectors; ancestors_[level] = that ancestor has a next
  // sibling (its guide line continues below this row).
  void setTree(int depth, const QVector<bool> &ancestors, bool hasNextSibling, bool hasChildren)
  {
    depth_ = depth;
    ancestors_ = ancestors;
    hasNextSibling_ = hasNextSibling;
    hasChildren_ = hasChildren;
    setProperty("treeDepth", depth);
    updateHeight();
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
    updateHeight();
    update();
  }

  void startRename()
  {
    if (renaming_) return;
    renaming_ = true;
    renameEdit_ = new QLineEdit(task_.title, this);
    renameEdit_->setObjectName(QStringLiteral("taskRenameEdit"));
    renameEdit_->setFont(uiFont(12));
    renameEdit_->setFrame(false);
    renameEdit_->setAccessibleName(QStringLiteral("Rename chat"));
    QPalette pal = renameEdit_->palette();
    pal.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().bgContainer);
    pal.setColor(QPalette::Text, theme().textPrimary);
    renameEdit_->setPalette(pal);
    const int indent = depth_ * 16;
    const int x = int((active_ ? 9.5 : 8.0)) + indent + 20;
    const QRect topLine = previewVisible() ? QRect(0, 1, width(), 26) : rect();
    renameEdit_->setGeometry(x, topLine.top() + 1, qMax(40, width() - x - 8),
                             qMax(20, topLine.height() - 2));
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
    updateHeight();
    update();
    QAbstractButton::enterEvent(event);
  }

  void leaveEvent(QEvent *event) override
  {
    hover_ = false;
    hoverTransition_.snap(0.0);
    updateHeight();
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
    const Theme &t = theme();
    const bool dark = t.dark;
    const QRectF pillRect = QRectF(rect()).adjusted(0.5, 1.0, -0.5, -1.0);
    if (active_) {
      if (!backdrop::surface(this, painter, pillRect, 6.5, backdrop::Level::Control)) {
        painter.setPen(QPen(t.alpha(t.violet, 0.55), 1.0));
        painter.setBrush(t.violetSoft);
        painter.drawRoundedRect(pillRect, 6.5, 6.5);
      }
      // Violet edge on the leading side of the selected chat.
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.violet);
      painter.drawRoundedRect(QRectF(pillRect.left() + 1.5, pillRect.center().y() - 6.0, 2.2, 12.0), 1.1, 1.1);
    } else if (hoverT_ > 0.001) {
      painter.setPen(Qt::NoPen);
      if (backdrop::active()) {
        painter.setBrush(QColor(255, 255, 255, int(12 * hoverT_)));
      } else {
        QColor wash = t.bgHover;
        wash.setAlphaF(qBound<qreal>(0.0, wash.alphaF() * hoverT_, 1.0));
        painter.setBrush(wash);
      }
      painter.drawRoundedRect(pillRect, 6.5, 6.5);
    }
    const int indent = depth_ * 16;
    if (depth_ > 0 && !backdrop::active()) {
      const QColor railColor = dark ? QColor(255, 255, 255, 36) : t.alpha(t.borderStrong, 0.65);
      painter.setPen(QPen(railColor, 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.setBrush(Qt::NoBrush);
      for (int lvl = 1; lvl < depth_; ++lvl) {
        if (lvl - 1 < ancestors_.size() && ancestors_[lvl - 1]) {
          const qreal gx = 9.5 + (lvl - 1) * 16;
          painter.drawLine(QPointF(gx, 0), QPointF(gx, height()));
        }
      }
      const qreal gx = 9.5 + (depth_ - 1) * 16;
      const qreal midY = height() / 2.0;
      const qreal r = 4.5;
      QPainterPath elbow;
      elbow.moveTo(gx, 0);
      elbow.lineTo(gx, qMax<qreal>(0.0, midY - r));
      elbow.quadTo(gx, midY, gx + r, midY);
      elbow.lineTo(gx + 7.5, midY);
      painter.drawPath(elbow);
      if (hasNextSibling_)
        painter.drawLine(QPointF(gx, qMax<qreal>(0.0, midY - r)), QPointF(gx, height()));
    }

    const bool expandedRow = previewVisible();
    const qreal topH = expandedRow ? 27.0 : height();
    const qreal topCenterY = topH / 2.0;
    const qreal iconX = (active_ ? 9.5 : 8.0) + indent;
    const bool hot = underMouse() || hover_ || active_;
    if (task_.pinned) {
      paintIcon(painter, QStringLiteral("pin"),
                QRectF(iconX, topCenterY - 6.5, 13, 13),
                active_ ? t.violet : t.textTertiary);
    } else {
      paintIcon(painter, QStringLiteral("chat"),
                QRectF(iconX, topCenterY - 6.5, 13, 13),
                active_ ? t.violet : (hot ? t.textSecondary : t.textMuted));
    }

    qreal textLeft = iconX + 19;
    const bool isPm = task_.teamRoleId == QStringLiteral("pm");
    if (isPm) {
      const QFont badgeFont = uiFont(9, QFont::DemiBold);
      const QString badge = QStringLiteral("PM");
      const qreal badgeW = qMax<qreal>(20.0, QFontMetricsF(badgeFont).horizontalAdvance(badge) + 8.0);
      const QRectF badgeRect(textLeft, topCenterY - 7.0, badgeW, 14);
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.alpha(t.accent, active_ ? 0.24 : 0.14));
      painter.drawRoundedRect(badgeRect, 3.0, 3.0);
      painter.setFont(badgeFont);
      painter.setPen(active_ ? t.accent : t.textSecondary);
      painter.drawText(badgeRect, Qt::AlignCenter, badge);
      textLeft += badgeW + 5.0;
    }

    const TaskStatus status = taskStatusFor(task_);
    const bool hasStatus = status != TaskStatus::None;
    const qreal statusSlot = hasStatus ? 16.0 : 0.0;
    const qreal statusCenterX = width() - 13.0;
    const bool showMenu = hot && !task_.running && !renaming_;
    const qreal menuSlot = showMenu ? 18.0 : 0.0;
    const bool showTime = !renaming_ && task_.updatedAt > 0 && width() >= 150;
    const QString timeStr = showTime ? compactRelativeTime(task_.updatedAt) : QString();
    const QFont timeFont = uiFont(10, QFont::Normal);
    const int timeW = showTime ? QFontMetrics(timeFont).horizontalAdvance(timeStr) : 0;
    const qreal rightReserve = 7.0 + statusSlot + menuSlot + (showTime ? timeW + 8.0 : 0.0);
    const QFont titleFont = uiFont(12, (active_ || hasChildren_) ? QFont::Medium : QFont::Normal);
    const QColor titleColor = active_ ? t.textPrimary : (hot ? t.textPrimary : t.textSecondary);
    if (!renaming_) {
      paintText(painter, QRectF(textLeft, 0, qMax(16.0, width() - textLeft - rightReserve), topH),
                task_.title, titleFont, titleColor);
    }

    if (showTime) {
      painter.setFont(timeFont);
      painter.setPen(t.textMuted);
      painter.drawText(QRectF(width() - 7.0 - statusSlot - timeW, 0, timeW + 2, topH),
                       Qt::AlignRight | Qt::AlignVCenter, timeStr);
    }
    if (showMenu) {
      paintIcon(painter, QStringLiteral("more"),
                QRectF(width() - 34.0, topCenterY - 7.0, 14, 14),
                active_ ? t.textSecondary : t.textMuted);
    }
    if (expandedRow && !renaming_) {
      const QFont previewFont = uiFont(10, QFont::Normal);
      paintText(painter, QRectF(textLeft, 26, qMax(16.0, width() - textLeft - 10.0), 17),
                task_.preview, previewFont, t.textMuted);
    }

    if (task_.running) {
      // .task-live: violet dot with soft pulsing halo.
      const qreal pulse = uiAnimationsEnabled() ? 0.5 + 0.5 * std::sin(angle_ * 3.14159265 / 180.0) : 0.5;
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.alpha(t.violet, 0.25 + 0.25 * pulse));
      painter.drawEllipse(QPointF(statusCenterX, topCenterY), 5.5, 5.5);
      painter.setBrush(t.violet);
      const qreal r = 2.8 + 0.5 * pulse;
      painter.drawEllipse(QPointF(statusCenterX, topCenterY), r, r);
    } else if (hasStatus) {
      QColor color = t.violet;
      switch (status) {
      case TaskStatus::NeedsApproval: color = t.warning; break;
      case TaskStatus::NeedsAnswer: color = t.info; break;
      case TaskStatus::Failed: color = t.danger; break;
      case TaskStatus::Unread: color = t.violet; break;
      default: break;
      }
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.alpha(color, 0.20));
      painter.drawEllipse(QPointF(statusCenterX, topCenterY), 5.0, 5.0);
      painter.setBrush(color);
      painter.drawEllipse(QPointF(statusCenterX, topCenterY), 2.8, 2.8);
    }
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && !renaming_)
      setFocus(Qt::MouseFocusReason);
    if (event->button() == Qt::LeftButton && underMouse()
        && event->position().x() >= width() - 34 && onMenu) {
      onMenu(event->globalPosition().toPoint());
      event->accept();
      return;
    }
    QAbstractButton::mousePressEvent(event);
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
  void syncStatusProperties()
  {
    setProperty("taskStatus", taskStatusKey(taskStatusFor(task_)));
    setProperty("hasPreview", !task_.preview.isEmpty());
    setProperty("needsApproval", task_.needsApproval);
    setProperty("needsAnswer", task_.needsAnswer);
    setProperty("failed", task_.failed);
    setProperty("unread", task_.unread);
    QString description;
    if (task_.teamRoleId == QStringLiteral("pm")) description = QStringLiteral("Project manager chat");
    const TaskStatus status = taskStatusFor(task_);
    if (status != TaskStatus::None) {
      if (!description.isEmpty()) description += QStringLiteral(" · ");
      description += taskStatusKey(status);
    }
    setAccessibleDescription(description);
  }

  bool previewVisible() const
  {
    return (active_ || hover_ || underMouse()) && !task_.preview.isEmpty();
  }

  void updateHeight()
  {
    const int target = previewVisible() ? 44 : 29;
    if (minimumHeight() != target || maximumHeight() != target) setFixedHeight(target);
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
    updateHeight();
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
    updateHeight();
    update();
  }

  TaskSummary task_;
  bool active_ = false;
  bool hover_ = false;
  qreal hoverT_ = 0.0;
  motion::HoverTransition hoverTransition_;
  int depth_ = 0;
  QVector<bool> ancestors_;
  bool hasNextSibling_ = false;
  bool hasChildren_ = false;
  bool wantAnimate_ = false;
  QTimer *timer_ = nullptr;
  qreal angle_ = 0;
  QLineEdit *renameEdit_ = nullptr;
  bool renaming_ = false;
};

// Ordinary chats are flat; only real subagent children draw tree lines (in
// TaskRow for depth > 0). This container deliberately draws no trunk/L-lines.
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

// Clean macOS Finder-style project folder header: chevron + folder + name + quiet count (swaps to "+" on hover).
// Clean macOS Finder-style project folder header: chevron + folder + name +
// pin + status dot + count; "+" and "…" appear on hover.
class GroupHead : public QWidget {
  Q_OBJECT
public:
  GroupHead(const QString &root, const QString &groupKey, const QString &name, int count,
            bool collapsed, bool current, bool pinned, TaskStatus status,
            QWidget *parent = nullptr)
       : QWidget(parent), root_(root), groupKey_(groupKey),
         hoverTransition_([this](qreal value) {
           hoverT_ = value;
           update();
         })
  {
    setFixedHeight(30);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setProperty("groupKey", groupKey);
    setProperty("projectPinned", pinned);
    setProperty("projectStatus", taskStatusKey(status));
    repaintOnThemeChange(this);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 0, 4, 0);
    layout->setSpacing(5);

    // Chevron + folder both stay visible (Finder-style disclosure).
    auto *lead = new QWidget(this);
    lead->setFixedSize(30, 16);
    auto *leadLayout = new QHBoxLayout(lead);
    leadLayout->setContentsMargins(0, 0, 0, 0);
    leadLayout->setSpacing(2);
    auto *caret = new DisclosureChevron(!collapsed, current, lead);
    caret->show();
    caret_ = caret;
    leadLayout->addWidget(caret, 0, Qt::AlignCenter);
    auto *folder = new MacFolderIconWidget(!collapsed, current, lead);
    folder_ = folder;
    folder_->show();
    leadLayout->addWidget(folder, 0, Qt::AlignCenter);
    layout->addWidget(lead);

    auto *nameLabel = new QLabel(name, this);
    nameLabel->setFont(uiFont(12, current ? QFont::DemiBold : QFont::Medium));
    const auto syncNameColor = [nameLabel, current] {
      QPalette namePalette;
      namePalette.setColor(QPalette::WindowText, current ? theme().textPrimary : theme().textSecondary);
      nameLabel->setPalette(namePalette);
    };
    syncNameColor();
    QObject::connect(&ThemeManager::instance(), &ThemeManager::changed, nameLabel, syncNameColor);
    nameLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(nameLabel, 1);

    if (pinned) {
      auto *pin = new PinGlyph(current, this);
      pin->setObjectName(QStringLiteral("projectPinIcon"));
      layout->addWidget(pin);
    }

    auto *statusDot = new ProjectStatusDot(status, this);
    statusDot_ = statusDot;
    layout->addWidget(statusDot);

    countBadge_ = new CountLabel(count, current, this);
    countBadge_->setObjectName(QStringLiteral("projectCount"));
    layout->addWidget(countBadge_);

    plusButton_ = new FolderPlusButton(QStringLiteral("plus"), this);
    plusButton_->setObjectName(QStringLiteral("projectAddButton"));
    plusButton_->setToolTip(QStringLiteral("New chat in ") + name);
    plusButton_->hide();
    connect(plusButton_, &QAbstractButton::clicked, this, [this] {
      if (onNew) onNew(root_);
    });
    layout->addWidget(plusButton_);

    moreButton_ = new FolderPlusButton(QStringLiteral("more"), this);
    moreButton_->setObjectName(QStringLiteral("projectMenuButton"));
    moreButton_->setToolTip(QStringLiteral("Project actions"));
    moreButton_->hide();
    connect(moreButton_, &QAbstractButton::clicked, this, [this] {
      if (onMenu) onMenu(moreButton_->mapToGlobal(QPoint(0, moreButton_->height())));
    });
    layout->addWidget(moreButton_);
    setToolTip(root.isEmpty() ? QStringLiteral("Chats without a project") : root);
  }

  QString projectKey() const { return groupKey_; }
  std::function<void()> onToggle;
  std::function<void(const QString &)> onNew;
  std::function<void(const QPoint &)> onMenu;

protected:
  void paintEvent(QPaintEvent *) override
  {
    if (hoverT_ <= 0.001) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    QColor wash = t.bgHover;
    wash.setAlphaF(qBound<qreal>(0.0, wash.alphaF() * hoverT_, 1.0));
    const QRectF bounds = QRectF(rect()).adjusted(0.0, 1.0, 0.0, -1.0);
    if (backdrop::active()) {
      p.setPen(Qt::NoPen);
      p.setBrush(QColor(255, 255, 255, int(12 * hoverT_)));
      p.drawRoundedRect(bounds, 7.0, 7.0);
      return;
    }
    p.setPen(Qt::NoPen);
    p.setBrush(wash);
    p.drawRoundedRect(bounds, 7.0, 7.0);
  }

  void enterEvent(QEnterEvent *) override
  {
    hoverTransition_.setTarget(1.0, this);
    if (plusButton_) plusButton_->show();
    if (moreButton_) moreButton_->show();
    update();
  }
  void leaveEvent(QEvent *) override
  {
    hoverTransition_.snap(0.0);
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
  CountLabel *countBadge_ = nullptr;
  ProjectStatusDot *statusDot_ = nullptr;
  FolderPlusButton *plusButton_ = nullptr;
  FolderPlusButton *moreButton_ = nullptr;
  QString root_;
  qreal hoverT_ = 0.0;
  motion::HoverTransition hoverTransition_;
  QPoint dragStart_;
  bool dragging_ = false;
  bool dragged_ = false;
  QWidget *caret_ = nullptr;
  QWidget *folder_ = nullptr;
  QString groupKey_;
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
    setFixedHeight(40);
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
      painter.setBrush(backdrop::active() ? QColor(255, 255, 255, 12) : t.bgHover);
      painter.drawRoundedRect(rect().adjusted(0, 1, 0, -1), 6, 6);
    }
    paintIcon(painter, QStringLiteral("bolt"), QRectF(8, 12, 13, 13),
              automation_.enabled ? t.primary : t.textMuted);
    paintText(painter, QRectF(28, 3, width() - 44, 18), automation_.title, uiFont(12),
              automation_.enabled ? t.textPrimary : t.textMuted);
    const QString meta = scheduleLabel(automation_.schedule) + QStringLiteral(" · ")
        + (automation_.lastRun > 0 ? relativeTime(automation_.lastRun) : QStringLiteral("never run"));
    paintText(painter, QRectF(28, 20, width() - 60, 14), meta, uiFont(10), t.textMuted);
    if (automation_.enabled) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.success);
      painter.drawEllipse(QPointF(width() - 16, height() / 2.0), 2.6, 2.6);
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

class ProfileRow : public QAbstractButton {
public:
  explicit ProfileRow(QWidget *parent = nullptr) : QAbstractButton(parent)
  {
    setFixedHeight(40);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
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
    const Theme &t = theme();
    if (underMouse()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(backdrop::active() ? QColor(255, 255, 255, 12) : t.bgHover);
      painter.drawRoundedRect(rect().adjusted(0, 1, 0, -1), 6, 6);
    }
    if (!photo_.isNull()) {
      QPainterPath clip;
      clip.addEllipse(QRectF(8, 9, 22, 22));
      painter.save();
      painter.setClipPath(clip);
      const QPixmap scaled = photo_.scaled(44, 44, Qt::KeepAspectRatioByExpanding,
                                           Qt::SmoothTransformation);
      painter.drawPixmap(QRectF(8, 9, 22, 22), scaled,
                         QRectF((scaled.width() - 44) / 2, (scaled.height() - 44) / 2, 44, 44));
      painter.restore();
    } else {
      painter.setPen(Qt::NoPen);
      painter.setBrush(color_.isValid() ? color_ : t.primary);
      painter.drawEllipse(QRectF(8, 9, 22, 22));
      painter.setPen(t.primaryFg);
      painter.setFont(uiFont(10, QFont::DemiBold));
      painter.drawText(QRectF(8, 9, 22, 22), Qt::AlignCenter, name_.left(1).toUpper());
    }

    paintText(painter, QRectF(38, 5, width() - 60, 16), name_, uiFont(11, QFont::Medium), t.textPrimary);
    paintText(painter, QRectF(38, 20, width() - 60, 14), plan_, uiFont(10), t.textMuted);
    paintIcon(painter, QStringLiteral("more"), QRectF(width() - 22, 14, 12, 12), t.textMuted);
  }

private:
  QString name_ = QStringLiteral("Not signed in");
  QString plan_ = QStringLiteral("Website sign-in required");
  QColor color_;
  QPixmap photo_;
};

QLabel *sectionLabel(const QString &text, QWidget *parent)
{
  // Clean muted sentence-case header matching Antigravity's sidebar rhythm.
  auto *label = new QLabel(text, parent);
  label->setFont(uiFont(11, QFont::Medium));
  QPalette palette;
  palette.setColor(QPalette::WindowText, theme().textTertiary);
  label->setPalette(palette);
  label->setContentsMargins(6, 10, 4, 4);
  return label;
}

QPushButton *makeSectionAction(const QString &text, QWidget *parent)
{
  auto *button = new QPushButton(text, parent);
  button->setFlat(true);
  button->setCursor(Qt::PointingHandCursor);
  button->setFont(uiFont(10, QFont::Medium));
  button->setFixedHeight(24);
  button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  const auto applyStyle = [button] {
    const Theme &t = theme();
    const bool glass = backdrop::active();
    const QColor hov = t.bgHover;
    const QString hoverBg = glass
        ? QStringLiteral("rgba(255,255,255,12)")
        : QStringLiteral("rgba(%1,%2,%3,%4)").arg(hov.red()).arg(hov.green()).arg(hov.blue()).arg(hov.alpha());
    const QString fgNormal = glass
        ? QStringLiteral("rgba(255,255,255,166)")
        : t.textTertiary.name();
    const QString fgHot = glass
        ? QStringLiteral("rgba(255,255,255,235)")
        : t.textPrimary.name();
    button->setStyleSheet(
        QStringLiteral("QPushButton { border: none; background: transparent; color: %1;"
                       "  padding: 0 7px; border-radius: 6px; }"
                       "QPushButton:hover { background: %2; color: %3; }")
            .arg(fgNormal, hoverBg, fgHot));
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
  auto *outer = new QVBoxLayout(slideHost_);
  // Inset slightly inside the floating rounded sidebar card (16px radius).
  outer->setContentsMargins(10, 6, 6, 10);
  outer->setSpacing(0);

  auto *head = new QWidget(slideHost_);
  auto *headLayout = new QVBoxLayout(head);
  // .sidebar-head { padding: 11px 10px 8px; gap: 7px; }
  headLayout->setContentsMargins(10, 11, 10, 8);
  headLayout->setSpacing(7);
  auto *viewNav = new QWidget(head);
  auto *viewNavLayout = new QHBoxLayout(viewNav);
  viewNavLayout->setContentsMargins(0, 0, 0, 0);
  viewNavLayout->setSpacing(4);
  auto *viewGroup = new QButtonGroup(this);
  viewGroup->setExclusive(true);
  struct ViewButtonDef { QString view; QString icon; QString tip; };
  const QVector<ViewButtonDef> viewDefs{
      {QStringLiteral("tasks"), QStringLiteral("chat"), QStringLiteral("Tasks")},
      {QStringLiteral("files"), QStringLiteral("files"), QStringLiteral("Project Tree")},
      {QStringLiteral("automations"), QStringLiteral("bolt"), QStringLiteral("Automations")},
  };
  for (const ViewButtonDef &def : viewDefs) {
    auto *button = new IconButton(def.icon, 15, viewNav);
    button->setFixedSize(30, 30);
    button->setRadius(8);
    button->setCheckable(true);
    button->setToolTip(def.tip);
    viewGroup->addButton(button);
    viewButtons_.insert(def.view, button);
    viewNavLayout->addWidget(button);
    connect(button, &QAbstractButton::clicked, this, [this, view = def.view] {
      activateView(view);
      if (view == QStringLiteral("files")) refreshFiles();
      emit viewChanged(view);
    });
  }
  viewNavLayout->addStretch(1);
  // Circular macOS-style sidebar collapse button (32x32, 15px sidebar glyph).
  auto *collapseBtn = new IconButton(QStringLiteral("sidebar"), 15, viewNav);
  collapseBtn->setFixedSize(32, 32);
  collapseBtn->setRadius(16);
  collapseBtn->setToolTip(QStringLiteral("Collapse sidebar (Ctrl+B)"));
  collapseBtn->setAccessibleName(QStringLiteral("Collapse sidebar"));
  connect(collapseBtn, &QAbstractButton::clicked, this, &Sidebar::collapseRequested);
  viewNavLayout->addWidget(collapseBtn);
  headLayout->addWidget(viewNav);
  auto *teamMode = new NavRow(QStringLiteral("user"), QStringLiteral("Team Mode"),
                             QString(), head);
  teamMode_ = teamMode;
  auto *newTask = new NavRow(QStringLiteral("plus"), QStringLiteral("New Task"),
                             QString(), head);
  auto *automations = new NavRow(QStringLiteral("bolt"), QStringLiteral("Automations"), {}, head);
  auto *search = new NavRow(QStringLiteral("search"), QStringLiteral("Search"), QStringLiteral("Ctrl K"), head);
  connect(teamMode, &QAbstractButton::clicked, this, &Sidebar::teamRequested);
  connect(newTask, &QAbstractButton::clicked, this, &Sidebar::newTaskRequested);
  connect(automations, &QAbstractButton::clicked, this, &Sidebar::automationsRequested);
  connect(search, &QAbstractButton::clicked, this, &Sidebar::searchRequested);
  headLayout->addWidget(teamMode);
  headLayout->addWidget(newTask);
  headLayout->addWidget(automations);
  headLayout->addWidget(search);
  outer->addWidget(head);

  auto *scroll = new ScrollArea(slideHost_);
  scroll->setBackgroundRole(true);
  auto *content = new QWidget;
  auto *contentLayout = new QVBoxLayout(content);
  contentLayout->setContentsMargins(10, 2, 10, 12);
  contentLayout->setSpacing(1);

  // ---- tasks view
  tasksPanel_ = new QWidget(content);
  auto *tasksLayout = new QVBoxLayout(tasksPanel_);
  tasksLayout->setContentsMargins(0, 0, 0, 0);
  tasksLayout->setSpacing(1);

  // index.html order: Workspaces head and switch, then Pinned, then Recent.
  auto *workspaceHead = new QWidget(tasksPanel_);
  auto *workspaceHeadLayout = new QHBoxLayout(workspaceHead);
  workspaceHeadLayout->setContentsMargins(0, 8, 0, 2);
  workspaceHeadLayout->addWidget(sectionLabel(QStringLiteral("Workspaces"), workspaceHead), 1);
  auto *addWorkspace = new IconButton(QStringLiteral("plus"), 13, workspaceHead);
  addWorkspace->setFixedSize(24, 24);
  addWorkspace->setRadius(4);
  addWorkspace->setToolTip(QStringLiteral("Add workspace folder"));
  connect(addWorkspace, &QAbstractButton::clicked, this, &Sidebar::projectAddRequested);
  workspaceHeadLayout->addWidget(addWorkspace);
  auto *collapse = new IconButton(QStringLiteral("sidebar"), 13, workspaceHead);
  collapse->setFixedSize(24, 24);
  collapse->setRadius(4);
  collapse->setToolTip(QStringLiteral("Collapse sidebar (Ctrl+B)"));
  connect(collapse, &QAbstractButton::clicked, this, &Sidebar::collapseRequested);
  workspaceHeadLayout->addWidget(collapse);
  tasksLayout->addWidget(workspaceHead);

  auto *workspace = new WorkspaceRow(tasksPanel_);
  connect(workspace, &QAbstractButton::clicked, this, &Sidebar::projectSwitchRequested);
  static_cast<WorkspaceRow *>(workspace)->onAdd = [this] { emit projectAddRequested(); };
  static_cast<WorkspaceRow *>(workspace)->onMenu = [this, workspace] {
    emit projectMenuRequested(workspace_, workspace->mapToGlobal(QPoint(8, workspace->height())));
  };
  workspaceRow_ = workspace;
  tasksLayout->addWidget(workspace);

  // Inline chat search (DSH workspace browser): filters the grouped task list
  // by title and recent message text, and shows matching chats even when
  // their project folder is collapsed.
  taskSearch_ = new QLineEdit(tasksPanel_);
  taskSearch_->setPlaceholderText(QStringLiteral("Search chats…"));
  taskSearch_->setClearButtonEnabled(true);
  taskSearch_->setFont(uiFont(11));
  taskSearch_->setFixedHeight(28);
  taskSearch_->addAction(QIcon(iconPixmap(QStringLiteral("search"), 12, theme().textMuted,
                                         devicePixelRatioF())),
                        QLineEdit::LeadingPosition);
  {
    QPalette palette = taskSearch_->palette();
    palette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().bgContainer);
    palette.setColor(QPalette::Text, theme().textPrimary);
    palette.setColor(QPalette::PlaceholderText, theme().textMuted);
    taskSearch_->setPalette(palette);
  }
  connect(taskSearch_, &QLineEdit::textChanged, this, [this](const QString &text) {
    emit taskSearchActiveChanged(!text.trimmed().isEmpty());
    rebuildTasks();
  });
  tasksLayout->addWidget(taskSearch_);
  tasksLayout->addSpacing(4);

  // Actionable sections above Pinned: hidden when empty, never duplicate a
  // chat shown in Pinned or a project group.
  auto *needsYouHead = sectionLabel(QStringLiteral("Needs you"), tasksPanel_);
  needsYouHead->setObjectName(QStringLiteral("needsYouHead"));
  needsYouHead->setContentsMargins(0, 6, 0, 2);
  needsYouHead_ = needsYouHead;
  needsYouHead->hide();
  tasksLayout->addWidget(needsYouHead);
  auto *needsYouHost = new QWidget(tasksPanel_);
  auto *needsYouLayout = new QVBoxLayout(needsYouHost);
  needsYouLayout->setContentsMargins(0, 0, 0, 0);
  needsYouLayout->setSpacing(1);
  needsYouHost->setObjectName(QStringLiteral("needsYouHost"));
  needsYouHost->hide();
  tasksLayout->addWidget(needsYouHost);

  auto *runningHead = sectionLabel(QStringLiteral("Running"), tasksPanel_);
  runningHead->setObjectName(QStringLiteral("runningHead"));
  runningHead->setContentsMargins(0, 6, 0, 2);
  runningHead_ = runningHead;
  runningHead->hide();
  tasksLayout->addWidget(runningHead);
  auto *runningHost = new QWidget(tasksPanel_);
  auto *runningLayout = new QVBoxLayout(runningHost);
  runningLayout->setContentsMargins(0, 0, 0, 0);
  runningLayout->setSpacing(1);
  runningHost->setObjectName(QStringLiteral("runningHost"));
  runningHost->hide();
  tasksLayout->addWidget(runningHost);

  auto *pinnedHead = sectionLabel(QStringLiteral("Pinned"), tasksPanel_);
  pinnedHead->setContentsMargins(0, 6, 0, 2);
  pinnedHead_ = pinnedHead;
  tasksLayout->addWidget(pinnedHead);

  auto *pinnedHost = new QWidget(tasksPanel_);
  auto *pinnedLayout = new QVBoxLayout(pinnedHost);
  pinnedLayout->setContentsMargins(0, 0, 0, 0);
  pinnedLayout->setSpacing(1);
  pinnedHost->setObjectName(QStringLiteral("pinnedHost"));
  tasksLayout->addWidget(pinnedHost);

  auto *recentHead = new QWidget(tasksPanel_);
  auto *recentLayout = new QHBoxLayout(recentHead);
  recentLayout->setContentsMargins(0, 10, 2, 2);
  recentLayout->setSpacing(4);
  auto *projectsLabel = sectionLabel(QStringLiteral("Projects"), recentHead);
  projectsLabel->setContentsMargins(6, 0, 0, 0);
  recentLayout->addWidget(projectsLabel, 1);
  auto *allTasks = makeSectionAction(QStringLiteral("All"), recentHead);
  allTasks->setToolTip(QStringLiteral("Show all conversations"));
  connect(allTasks, &QPushButton::clicked, this, [this, allTasks] {
    showAllTasks_ = !showAllTasks_;
    allTasks->setText(showAllTasks_ ? QStringLiteral("Less") : QStringLiteral("All"));
    allTasks->setToolTip(showAllTasks_ ? QStringLiteral("Show fewer conversations")
                                       : QStringLiteral("Show all conversations"));
    rebuildTasks();
  });
  recentLayout->addWidget(allTasks, 0, Qt::AlignRight | Qt::AlignVCenter);
  tasksLayout->addWidget(recentHead);

  taskHost_ = new QWidget(tasksPanel_);
  auto *taskHost = taskHost_;
  auto *taskLayout = new QVBoxLayout(taskHost);
  taskLayout->setContentsMargins(0, 2, 0, 2);
  taskLayout->setSpacing(2);
  taskHost->setObjectName(QStringLiteral("taskHost"));
  taskHost->setAcceptDrops(true);
  taskHost->installEventFilter(this);
  tasksLayout->addWidget(taskHost);

  tasksNoResults_ = new QLabel(QStringLiteral("No matching chats"), tasksPanel_);
  tasksNoResults_->setAlignment(Qt::AlignCenter);
  tasksNoResults_->setFont(uiFont(11));
  {
    QPalette palette = tasksNoResults_->palette();
    palette.setColor(QPalette::WindowText, theme().textMuted);
    tasksNoResults_->setPalette(palette);
  }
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
  emptyText->setFont(uiFont(11));
  QPalette emptyPalette;
  emptyPalette.setColor(QPalette::WindowText, theme().textMuted);
  emptyText->setPalette(emptyPalette);
  emptyLayout->addWidget(emptyArt);
  emptyLayout->addWidget(emptyText);
  tasksEmpty_ = empty;
  tasksLayout->addWidget(empty);
  tasksLayout->addStretch(1);

  // The Workspaces head + switch live in the scroll area above every panel
  // (index.html sidebar-scroll order), visible in all views.
  auto *sharedHead = new QWidget(content);
  auto *sharedLayout = new QVBoxLayout(sharedHead);
  sharedLayout->setContentsMargins(0, 0, 0, 0);
  sharedLayout->setSpacing(1);
  sharedLayout->addWidget(workspaceHead);
  sharedLayout->addWidget(workspace);
  contentLayout->addWidget(sharedHead);
  contentLayout->addWidget(tasksPanel_);

  // ---- files view
  filesPanel_ = new QWidget(content);
  auto *filesLayout = new QVBoxLayout(filesPanel_);
  filesLayout->setContentsMargins(0, 0, 0, 0);
  filesLayout->setSpacing(2);
  auto *filesHead = new QWidget(filesPanel_);
  auto *filesHeadLayout = new QHBoxLayout(filesHead);
  filesHeadLayout->setContentsMargins(2, 0, 2, 4);
  filesTitle_ = sectionLabel(QStringLiteral("Project files"), filesHead);
  filesTitle_->setContentsMargins(6, 0, 0, 0);
  filesHeadLayout->addWidget(filesTitle_, 1);
  auto *refresh = makeSectionAction(QStringLiteral("Refresh"), filesHead);
  connect(refresh, &QPushButton::clicked, this, &Sidebar::refreshFiles);
  filesHeadLayout->addWidget(refresh, 0, Qt::AlignRight | Qt::AlignVCenter);
  filesLayout->addWidget(filesHead);

  // Inline workspace search (DSH files pane): matching relative paths are
  // listed flat while the field holds text; clearing restores the tree.
  fileSearch_ = new QLineEdit(filesPanel_);
  fileSearch_->setPlaceholderText(QStringLiteral("Search project files…"));
  fileSearch_->setClearButtonEnabled(true);
  fileSearch_->setFont(uiFont(11));
  fileSearch_->setFixedHeight(28);
  fileSearch_->addAction(QIcon(iconPixmap(QStringLiteral("search"), 12, theme().textMuted,
                                         devicePixelRatioF())),
                         QLineEdit::LeadingPosition);
  {
    QPalette palette = fileSearch_->palette();
    palette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().bgContainer);
    palette.setColor(QPalette::Text, theme().textPrimary);
    palette.setColor(QPalette::PlaceholderText, theme().textMuted);
    fileSearch_->setPalette(palette);
  }
  fileSearchTimer_ = new QTimer(this);
  fileSearchTimer_->setSingleShot(true);
  fileSearchTimer_->setInterval(160);
  connect(fileSearchTimer_, &QTimer::timeout, this,
          [this] { filterFiles(fileSearch_ ? fileSearch_->text() : QString()); });
  connect(fileSearch_, &QLineEdit::textChanged, this, [this] {
    if (fileSearchTimer_) fileSearchTimer_->start();
  });
  filesLayout->addWidget(fileSearch_);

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
  filesEmptyText->setFont(uiFont(12));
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
  automationsLayout->setSpacing(1);
  auto *automationsHead = new QWidget(automationsPanel_);
  auto *automationsHeadLayout = new QHBoxLayout(automationsHead);
  automationsHeadLayout->setContentsMargins(8, 0, 4, 4);
  automationsHeadLayout->addWidget(sectionLabel(QStringLiteral("Automations"), automationsHead), 1);
  auto *automationNew = new QLabel(QStringLiteral("New"), automationsHead);
  automationNew->setFont(uiFont(10));
  automationNew->setCursor(Qt::PointingHandCursor);
  QPalette newPalette;
  newPalette.setColor(QPalette::WindowText, theme().textMuted);
  automationNew->setPalette(newPalette);
  automationsHeadLayout->addWidget(automationNew);
  automationsLayout->addWidget(automationsHead);

  auto *automationHost = new QWidget(automationsPanel_);
  auto *automationHostLayout = new QVBoxLayout(automationHost);
  automationHostLayout->setContentsMargins(0, 0, 0, 0);
  automationHostLayout->setSpacing(1);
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
  automationHint->setFont(uiFont(11));
  QPalette hintPalette;
  hintPalette.setColor(QPalette::WindowText, theme().textMuted);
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
  outer->addWidget(scroll, 1);

  auto *foot = new QWidget(slideHost_);
  auto *footLayout = new QVBoxLayout(foot);
  footLayout->setContentsMargins(8, 8, 8, 8);
  footLayout->setSpacing(3);
  auto *profile = new ProfileRow(foot);
  connect(profile, &QAbstractButton::clicked, this, &Sidebar::profileRequested);
  profileRow_ = profile;
  footLayout->addWidget(profile);
  outer->addWidget(foot);

  automationNew->installEventFilter(this);
  connect(newTask, &QAbstractButton::clicked, this, [this] { activateView(QStringLiteral("tasks")); });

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

Sidebar::~Sidebar() = default;

void Sidebar::setWorkspace(const QString &path)
{
  const bool changed = path != workspace_;
  workspace_ = path;
  static_cast<WorkspaceRow *>(workspaceRow_)->setWorkspace(path);
  if (taskSearch_) {
    const QString name = path.isEmpty() ? QString() : QFileInfo(QDir::cleanPath(path)).fileName();
    taskSearch_->setPlaceholderText(name.isEmpty() ? QStringLiteral("Search chats…")
                                                  : QStringLiteral("Search chats in %1…").arg(name));
  }
  if (filesTitle_) {
    filesTitle_->setText(path.isEmpty() ? QStringLiteral("PROJECT FILES")
                                        : QFileInfo(path).fileName().toUpper());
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
  auto *pinnedHost = findChild<QWidget *>(QStringLiteral("pinnedHost"));
  auto *taskHost = findChild<QWidget *>(QStringLiteral("taskHost"));
  auto *needsYouHost = findChild<QWidget *>(QStringLiteral("needsYouHost"));
  auto *runningHost = findChild<QWidget *>(QStringLiteral("runningHost"));
  if (!pinnedHost || !taskHost || !needsYouHost || !runningHost) return;
  auto *pinnedLayout = qobject_cast<QVBoxLayout *>(pinnedHost->layout());
  auto *taskLayout = qobject_cast<QVBoxLayout *>(taskHost->layout());
  auto *needsYouLayout = qobject_cast<QVBoxLayout *>(needsYouHost->layout());
  auto *runningLayout = qobject_cast<QVBoxLayout *>(runningHost->layout());
  if (!pinnedLayout || !taskLayout || !needsYouLayout || !runningLayout) return;

  // Reuse row widgets by session id across rebuilds so title/running/pinned
  // and order updates mutate existing rows instead of recreating every row.
  QHash<QString, TaskRow *> reusedRows;
  QHash<QString, QPoint> oldCenters;
  const bool hadRowsBefore = !findChildren<TaskRow *>().isEmpty();
  for (TaskRow *row : findChildren<TaskRow *>()) {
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
    head->setVisible(populated);
    host->setVisible(populated);
  };
  renderSection(QStringLiteral("needs-you"), needsYouHead_, needsYouHost, needsYouLayout);
  renderSection(QStringLiteral("running"), runningHead_, runningHost, runningLayout);

  // ---- Pinned: all pinned chats reachable (no six-row cap)
  for (const SidebarChatNode &node : model.pinnedRows)
    pinnedLayout->addWidget(makeRow(node.task, pinnedHost));
  pinnedHead_->setVisible(!model.pinnedRows.isEmpty());
  pinnedHost->setVisible(!model.pinnedRows.isEmpty());

  // ---- Projects: grouped by team project id / folder, date-bucketed.
  for (const SidebarProjectGroup &group : model.projects) {
    const bool showChildren = group.expanded && group.visibleCount > 0;
    auto *card = new ProjectFolderCard(group.isCurrent, showChildren, taskHost);
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(0, 0, 0, 0);
    cardLayout->setSpacing(0);

    auto *head = new GroupHead(group.root, group.key, group.title, group.chatCount,
                               !group.expanded, group.isCurrent, group.pinned, group.status, card);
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
    head->onNew = [this, root](const QString &) { emit projectNewRequested(root); };
    head->onMenu = [this, groupKey](const QPoint &position) {
      emit projectMenuRequested(groupKey, position);
    };
    cardLayout->addWidget(head);

    if (showChildren) {
      auto *chatsHost = new ProjectChatsContainer(group.isCurrent, card);
      auto *chatsLayout = new QVBoxLayout(chatsHost);
      chatsLayout->setContentsMargins(21, 4, 5, 5);
      chatsLayout->setSpacing(2);
      const auto addNode = [&](const SidebarChatNode &node) {
        TaskRow *row = makeRow(node.task, chatsHost);
        row->setTree(node.depth, node.ancestors, node.hasNextSibling, node.hasChildren);
        chatsLayout->addWidget(row);
      };
      for (const SidebarChatNode &node : group.pmRows) addNode(node);
      for (const SidebarDateSection &section : group.dateSections) {
        auto *bucketLabel = new QLabel(section.label, chatsHost);
        bucketLabel->setObjectName(QStringLiteral("dateBucketLabel"));
        bucketLabel->setProperty("dateBucket", section.label);
        bucketLabel->setFont(uiFont(10, QFont::DemiBold));
        QPalette bucketPalette;
        bucketPalette.setColor(QPalette::WindowText, theme().textMuted);
        bucketLabel->setPalette(bucketPalette);
        bucketLabel->setContentsMargins(5, 5, 0, 1);
        chatsLayout->addWidget(bucketLabel);
        for (const SidebarChatNode &node : section.rows) addNode(node);
      }
      if (group.hiddenCount > 0) {
        auto *showMore = makeSectionAction(QStringLiteral("Show more"), chatsHost);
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

  for (TaskRow *row : reusedRows) row->deleteLater();

  tasksEmpty_->setVisible(tasks_.isEmpty());
  if (tasksNoResults_) {
    const bool searching = !taskQuery().isEmpty();
    tasksNoResults_->setVisible(searching && !tasks_.isEmpty() && !model.hasVisibleTasks);
  }

  // Sidebar insert/move motion (180 ms). Skipped for hidden sidebars (initial
  // history load), disabled animations, and non-visible rows.
  if (hadRowsBefore && isVisible() && !tasks_.isEmpty() && lazycoder::uiAnimationsEnabled()) {
    QVector<QPointer<TaskRow>> animRows;
    for (TaskRow *row : findChildren<TaskRow *>()) {
      if (row->isVisible()) animRows.append(row);
    }
    QTimer::singleShot(0, this, [animRows, oldCenters]() {
      if (!lazycoder::uiAnimationsEnabled()) return;
      for (const QPointer<TaskRow> &ptr : animRows) {
        TaskRow *row = ptr.data();
        if (!row || !row->isVisible()) continue;
        const QString id = row->task().id;
        if (!oldCenters.contains(id)) {
          motion::animateRowIn(row, motion::SidebarMoveMs, motion::RowRisePx);
          continue;
        }
        QWidget *parent = row->parentWidget();
        if (!parent) continue;
        const QPoint targetCenter = row->geometry().center();
        const QPoint oldInParent = parent->mapFromGlobal(oldCenters.value(id));
        if ((oldInParent - targetCenter).manhattanLength() <= 4) continue;
        const QRect target = row->geometry();
        const QPoint delta = oldInParent - targetCenter;
        row->setGeometry(target.translated(delta));
        auto *slide = new QPropertyAnimation(row, "geometry", row);
        slide->setDuration(motion::SidebarMoveMs);
        slide->setStartValue(target.translated(delta));
        slide->setEndValue(target);
        slide->setEasingCurve(QEasingCurve::OutCubic);
        slide->start(QAbstractAnimation::DeleteWhenStopped);
        auto *effect = new QGraphicsOpacityEffect(row);
        effect->setOpacity(0.45);
        row->setGraphicsEffect(effect);
        auto *fade = new QPropertyAnimation(effect, "opacity", row);
        fade->setDuration(motion::SidebarMoveMs);
        fade->setStartValue(0.45);
        fade->setEndValue(1.0);
        fade->setEasingCurve(QEasingCurve::OutCubic);
        QObject::connect(fade, &QPropertyAnimation::finished, row, [row] {
          if (row) row->setGraphicsEffect(nullptr);
        });
        fade->start(QAbstractAnimation::DeleteWhenStopped);
      }
    });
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
  if (tasksPanel_) tasksPanel_->setVisible(view == QStringLiteral("tasks"));
  if (filesPanel_) filesPanel_->setVisible(view == QStringLiteral("files"));
  if (automationsPanel_) automationsPanel_->setVisible(view == QStringLiteral("automations"));
  for (auto it = viewButtons_.constBegin(); it != viewButtons_.constEnd(); ++it) {
    const bool selected = it.key() == view;
    if (IconButton *button = it.value()) {
      button->setActive(selected);
      button->setChecked(selected);
    }
  }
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
    const QRectF card(8.0, 4.0, logical.width() - 12.0, logical.height() - 12.0);
    if (backdrop::active()) {
      backdrop::paintGlass(this, p, card, 16, 75);
    } else {
      const Theme &t = theme();
      p.setPen(QPen(t.border, 1));
      p.setBrush(t.bgSubtle);
      p.drawRoundedRect(card, 16, 16);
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
  const Theme &t = theme();
  const QRectF card(8.0, 4.0, qMax<qreal>(0, width() - 12.0), qMax<qreal>(0, height() - 12.0));
  if (backdrop::active()) {
    backdrop::paintGlass(this, painter, card, 16, 75);
  } else {
    painter.setPen(QPen(t.border, 1));
    painter.setBrush(t.bgSubtle);
    painter.drawRoundedRect(card, 16, 16);
  }
  if (resizing_) {
    painter.setPen(QPen(t.primary, 1.5));
    painter.drawLine(width() - 3, 18, width() - 3, height() - 18);
  }
}

bool Sidebar::eventFilter(QObject *watched, QEvent *event)
{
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
          dropIndicator_->setStyleSheet(QStringLiteral("background:#4a9eff;"));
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
  // "New" in the automations header is a plain label; treat a click as a button.
  if (event->type() == QEvent::MouseButtonRelease && watched->inherits("QLabel")) {
    auto *label = static_cast<QLabel *>(watched);
    if (label->text() == QStringLiteral("New") && automationsPanel_->isVisible()) {
      emit automationNewRequested();
      return true;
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

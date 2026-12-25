#include "ui/dockerpanel.h"

#include "ui/icons.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "ui/widgets.h"
#include "ui/glass_prompts.h"

#include <QAbstractButton>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QTabWidget>
#include <QTextEdit>
#include <QFutureWatcher>
#include <QTimer>
#include <QtConcurrent>
#include <QTreeWidget>

#include <array>
#include <QVBoxLayout>

namespace lazycoder {

namespace {

QLabel *makeLabel(const QString &text, const QColor &color, const QFont &font, QWidget *parent)
{
  auto *label = new QLabel(text, parent);
  label->setFont(font);
  QPalette palette;
  palette.setColor(QPalette::WindowText, color);
  palette.setColor(QPalette::Text, color);
  palette.setColor(QPalette::ButtonText, color);
  label->setPalette(palette);
  return label;
}

// Container card surface.
class ContainerCard : public QWidget {
public:
  explicit ContainerCard(QWidget *parent = nullptr) : QWidget(parent)
  {
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

protected:
  void enterEvent(QEnterEvent *) override { update(); }
  void leaveEvent(QEvent *) override { update(); }
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (backdrop::surface(this, painter, bounds, 8, backdrop::Level::Card)) {
      if (underMouse()) {
        painter.setPen(QPen(t.alpha(t.accent, 0.45), 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(bounds, 8, 8);
      }
    } else {
      painter.setPen(QPen(underMouse() ? t.alpha(t.accent, 0.45) : t.borderTertiary, 1));
      painter.setBrush(underMouse() ? t.bgHover : t.bgSubtle);
      painter.drawRoundedRect(bounds, 8, 8);
    }
  }
};

// Dedicated top-edge resize handle (same pattern as MainWindow's
// PanelResizeHandle): the cursor is set on the handle itself, so it shows
// the vertical-resize cursor exactly over the strip regardless of the
// widgets below it. (The previous panel-level y<=8 hit test never saw
// hover moves because the header child covers that strip.)
class TopResizeHandle : public QWidget {
public:
  explicit TopResizeHandle(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(8);
    setCursor(Qt::SizeVerCursor);
    setAttribute(Qt::WA_Hover);
    setMouseTracking(true);
    repaintOnThemeChange(this);
  }

  std::function<void(int)> onDrag; // incremental deltaY (up positive)
  std::function<void()> onRelease;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (!backdrop::active()) {
      painter.setPen(QPen(t.borderTertiary, 1));
      painter.drawLine(0, 0, width(), 0);
    }
    const bool hot = dragging_ || underMouse();
    painter.setPen(Qt::NoPen);
    painter.setBrush(hot ? t.alpha(t.accent, 0.85) : t.alpha(t.borderStrong, 0.4));
    painter.drawRoundedRect(QRectF(width() / 2.0 - 14, 1, 28, hot ? 3 : 2), 1.5, 1.5);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
    dragging_ = true;
    lastGlobalY_ = int(event->globalPosition().y());
    grabMouse();
    update();
  }

  void mouseMoveEvent(QMouseEvent *event) override
  {
    if (!dragging_) return QWidget::mouseMoveEvent(event);
    const int gy = int(event->globalPosition().y());
    const int dy = lastGlobalY_ - gy;
    lastGlobalY_ = gy;
    if (dy != 0 && onDrag) onDrag(dy);
    update();
  }

  void mouseReleaseEvent(QMouseEvent *event) override
  {
    if (!dragging_) return QWidget::mouseReleaseEvent(event);
    dragging_ = false;
    releaseMouse();
    update();
    if (onRelease) onRelease();
  }

private:
  bool dragging_ = false;
  int lastGlobalY_ = 0;
};

// Accent-tinted card (compose project header).
class AccentCard : public QWidget {
public:
  explicit AccentCard(QWidget *parent = nullptr) : QWidget(parent)
  {
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

protected:
  void enterEvent(QEnterEvent *) override { update(); }
  void leaveEvent(QEvent *) override { update(); }
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    backdrop::surface(this, painter, bounds, 8, backdrop::Level::Card);
    painter.setPen(QPen(t.alpha(t.accent, 0.4), 1));
    painter.setBrush(t.alpha(t.accent, underMouse() ? 0.16 : 0.10));
    painter.drawRoundedRect(bounds, 8, 8);
  }
};

// Small uppercase state pill (RUNNING / EXITED / CREATED ...).
class StatePill : public QWidget {
public:
  StatePill(const QString &text, const QColor &color, QWidget *parent = nullptr)
      : QWidget(parent), text_(text), color_(color)
  {
    const int w = QFontMetrics(uiFont(10, QFont::DemiBold)).horizontalAdvance(text_) + 14;
    setFixedSize(w, 18);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, painter, bounds, 9, backdrop::Level::Control)) {
      painter.setPen(QPen(theme().alpha(color_, 0.45), 1));
      painter.setBrush(theme().alpha(color_, 0.15));
      painter.drawRoundedRect(bounds, 9, 9);
    }
    painter.setFont(uiFont(10, QFont::DemiBold));
    painter.setPen(color_);
    painter.drawText(rect(), Qt::AlignCenter, text_);
  }

private:
  QString text_;
  QColor color_;
};

// Filled (running) or hollow (stopped) status dot pixmap, 12px logical.
QPixmap dotPixmap(const QColor &color, bool filled, qreal dpr)
{
  const int px = int(12 * dpr);
  QPixmap pixmap(px, px);
  pixmap.setDevicePixelRatio(dpr);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const QRectF dot(3 * dpr, 3 * dpr, 6 * dpr, 6 * dpr);
  if (filled) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
  } else {
    painter.setPen(QPen(color, qMax(1.0, 1.2 * dpr)));
    painter.setBrush(Qt::transparent);
  }
  painter.drawEllipse(dot);
  return pixmap;
}

// Centered empty-state card: tinted icon chip, title, wrapped description.
QWidget *makeEmptyState(QWidget *parent, const QString &icon, ChipTone tone, const QString &title,
                        const QString &desc)
{
  auto *card = new ContainerCard(parent);
  auto *layout = new QVBoxLayout(card);
  layout->setContentsMargins(18, 22, 18, 22);
  layout->setSpacing(8);
  auto *chip = new IconChip(icon, tone, 40, card);
  layout->addWidget(chip, 0, Qt::AlignHCenter);
  auto *titleLabel = makeLabel(title, theme().textPrimary, uiFont(13, QFont::DemiBold), card);
  titleLabel->setAlignment(Qt::AlignCenter);
  layout->addWidget(titleLabel);
  auto *descLabel = makeLabel(desc, theme().textMuted, uiFont(11), card);
  descLabel->setAlignment(Qt::AlignCenter);
  descLabel->setWordWrap(true);
  layout->addWidget(descLabel);
  return card;
}

// One dashboard stat mini-card: icon chip, big value, caption, sub-caption.
QWidget *makeStatCard(QWidget *parent, const QString &icon, ChipTone tone, const QString &value,
                      const QString &label, const QString &sub)
{
  auto *card = new ContainerCard(parent);
  card->setFixedHeight(62);
  auto *layout = new QHBoxLayout(card);
  layout->setContentsMargins(12, 8, 12, 8);
  layout->setSpacing(10);
  layout->addWidget(new IconChip(icon, tone, 30, card), 0, Qt::AlignVCenter);
  auto *texts = new QWidget(card);
  auto *textLayout = new QVBoxLayout(texts);
  textLayout->setContentsMargins(0, 0, 0, 0);
  textLayout->setSpacing(1);
  textLayout->addWidget(makeLabel(value, theme().textPrimary, uiFont(15, QFont::DemiBold), texts));
  textLayout->addWidget(makeLabel(label.toUpper(), theme().textMuted, uiFont(10, QFont::DemiBold), texts));
  if (!sub.isEmpty())
    textLayout->addWidget(makeLabel(sub, theme().textTertiary, uiFont(10), texts));
  layout->addWidget(texts, 1);
  return card;
}

constexpr int kKindRole = Qt::UserRole;
constexpr int kKeyRole = Qt::UserRole + 1;

// One console log source: container plus its palette slot. Fetched whole on
// a worker thread so the UI never blocks on docker CLI round-trips.
struct ConsoleTarget {
  DockerContainer container;
  int colorIndex = 0;
};

} // namespace

DockerPanel::DockerPanel(QWidget *parent) : QWidget(parent)
{
  setAutoFillBackground(false);
  repaintOnThemeChange(this);
  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  // Top-edge drag handle (own cursor + grip painting; see TopResizeHandle).
  auto *resizeHandle = new TopResizeHandle(this);
  resizeHandle->onDrag = [this](int dy) {
    setFixedHeight(qBound(160, height() + dy, 800));
  };
  resizeHandle->onRelease = [this] { emit heightChanged(height()); };
  outer->addWidget(resizeHandle);

  // Header bar.
  auto *head = new QWidget(this);
  head_ = head;
  auto *headLayout = new QHBoxLayout(head);
  headLayout->setContentsMargins(12, 6, 8, 6);
  headLayout->setSpacing(8);
  auto *dockerIcon = new QLabel(head);
  dockerIcon->setPixmap(iconPixmap(QStringLiteral("docker"), 16, theme().accent, devicePixelRatioF()));
  headLayout->addWidget(dockerIcon, 0, Qt::AlignVCenter);
  headLayout->addWidget(makeLabel(QStringLiteral("Docker"), theme().textPrimary,
                                  uiFont(12, QFont::DemiBold), head), 0, Qt::AlignVCenter);
  auto *rootLabel = makeLabel(service_.workspaceRoot(), theme().textMuted, uiFont(11), head);
  rootLabel->setObjectName(QStringLiteral("dockerRootLabel"));
  headLayout->addWidget(rootLabel, 0, Qt::AlignVCenter);
  statusDot_ = new QLabel(head);
  statusDot_->setFixedSize(12, 12);
  statusDot_->setPixmap(dotPixmap(theme().textTertiary, false, devicePixelRatioF()));
  headLayout->addWidget(statusDot_, 0, Qt::AlignVCenter);
  statusLabel_ = makeLabel(QStringLiteral("—"), theme().textMuted, uiFont(11), head);
  headLayout->addWidget(statusLabel_, 0, Qt::AlignVCenter);
  headLayout->addStretch(1);
  auto *refreshButton = new IconButton(QStringLiteral("refresh"), 13, head);
  refreshButton->setFixedSize(24, 24);
  refreshButton->setRadius(6);
  refreshButton->setToolTip(QStringLiteral("Refresh"));
  connect(refreshButton, &QAbstractButton::clicked, this, [this] { refresh(); });
  headLayout->addWidget(refreshButton, 0, Qt::AlignVCenter);
  auto *closeButton = new IconButton(QStringLiteral("close"), 12, head);
  closeButton->setFixedSize(24, 24);
  closeButton->setRadius(6);
  closeButton->setToolTip(QStringLiteral("Close Docker panel"));
  connect(closeButton, &QAbstractButton::clicked, this, [this] { emit closeRequested(); });
  headLayout->addWidget(closeButton, 0, Qt::AlignVCenter);
  outer->addWidget(head);

  // Body: tree | tabs.
  auto *body = new QWidget(this);
  auto *bodyLayout = new QHBoxLayout(body);
  bodyLayout->setContentsMargins(0, 0, 0, 0);
  bodyLayout->setSpacing(0);

  tree_ = new QTreeWidget(body);
  tree_->setHeaderHidden(true);
  tree_->setFixedWidth(228);
  tree_->setIndentation(14);
  tree_->setUniformRowHeights(true);
  {
    QPalette palette = tree_->palette();
    palette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().bgSubtle);
    palette.setColor(QPalette::Text, theme().textSecondary);
    palette.setColor(QPalette::WindowText, theme().textSecondary);
    palette.setColor(QPalette::Highlight, backdrop::active() ? QColor(Qt::transparent) : theme().bgActive);
    palette.setColor(QPalette::HighlightedText, theme().textPrimary);
    tree_->setPalette(palette);
    tree_->setFont(uiFont(12));
  }
  // Tree/tab stylesheets are applied by applyStyles() at the end of the
  // ctor and re-applied on theme change (they bake theme colors).
  connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *current) {
    if (!current) return;
    const QString kind = current->data(0, kKindRole).toString();
    const QString key = current->data(0, kKeyRole).toString();
    if (kind == QStringLiteral("project")) selectKind(SelKind::Project, key);
    else if (kind == QStringLiteral("container")) selectKind(SelKind::Container, key);
    else if (kind == QStringLiteral("section")) selectKind(SelKind::Section, key);
  });
  bodyLayout->addWidget(tree_);

  tabs_ = new QTabWidget(body);
  tabs_->setDocumentMode(true);
  // Tab stylesheet applied by applyStyles() (see above).
  {
    QPalette palette = tabs_->palette();
    const QColor tabBg = backdrop::active() ? QColor(Qt::transparent) : theme().bgContainer;
    palette.setColor(QPalette::Window, tabBg);
    palette.setColor(QPalette::Base, tabBg);
    palette.setColor(QPalette::WindowText, theme().textSecondary);
    tabs_->setPalette(palette);
    tabs_->setFont(uiFont(12));
  }

  // Dashboard tab: rebuilt scroll content.
  auto *dashScroll = new QScrollArea(tabs_);
  dashScroll->setObjectName(QStringLiteral("dockerDashScroll"));
  dashScroll->setWidgetResizable(true);
  dashScroll->setFrameShape(QFrame::NoFrame);
  dashScroll->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  dashHost_ = new QWidget(dashScroll);
  dashLayout_ = new QVBoxLayout(dashHost_);
  dashLayout_->setContentsMargins(14, 12, 14, 14);
  dashLayout_->setSpacing(8);
  dashTitle_ = makeLabel(QString(), theme().textPrimary, uiFont(13, QFont::DemiBold), dashHost_);
  dashLayout_->addWidget(dashTitle_);
  dashLayout_->addStretch(1);
  dashScroll->setWidget(dashHost_);
  dashHost_->setAutoFillBackground(false);
  tabs_->addTab(dashScroll, QStringLiteral("Dashboard"));

  // Console tab.
  auto *consoleHost = new QWidget(tabs_);
  auto *consoleLayout = new QVBoxLayout(consoleHost);
  consoleLayout->setContentsMargins(0, 0, 0, 0);
  consoleLayout->setSpacing(0);
  auto *consoleBar = new QWidget(consoleHost);
  auto *consoleBarLayout = new QHBoxLayout(consoleBar);
  consoleBarLayout->setContentsMargins(12, 6, 12, 6);
  consoleBarLayout->setSpacing(8);
  auto *consoleIcon = new QLabel(consoleBar);
  consoleIcon->setPixmap(iconPixmap(QStringLiteral("terminal"), 13, theme().textTertiary,
                                     devicePixelRatioF()));
  consoleBarLayout->addWidget(consoleIcon, 0, Qt::AlignVCenter);
  consoleTarget_ = makeLabel(QStringLiteral("Logs · all containers"), theme().textMuted,
                             uiFont(11, QFont::DemiBold), consoleBar);
  consoleBarLayout->addWidget(consoleTarget_, 0, Qt::AlignVCenter);
  consoleBarLayout->addStretch(1);
  consoleBarLayout->addWidget(makeLabel(QStringLiteral("Last 200 lines"),
                                        theme().textTertiary, uiFont(10), consoleBar),
                              0, Qt::AlignVCenter);
  consoleLayout->addWidget(consoleBar);
  console_ = new QTextEdit(consoleHost);
  console_->document()->setDocumentMargin(10);
  console_->setReadOnly(true);
  console_->setFrameShape(QFrame::NoFrame);
  console_->setFont(codeFont(10.5));
  console_->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  console_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  {
    QPalette palette = console_->palette();
    palette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().codeBg);
    palette.setColor(QPalette::Text, theme().textSecondary);
    console_->setPalette(palette);
  }
  consoleLayout->addWidget(console_);
  tabs_->addTab(consoleHost, QStringLiteral("Console"));
  bodyLayout->addWidget(tabs_, 1);
  outer->addWidget(body, 1);

  timer_ = new QTimer(this);
  timer_->setInterval(3000);
  connect(timer_, &QTimer::timeout, this, [this] { refresh(); });

  // All daemon work (list / logs / actions) runs on the QtConcurrent pool;
  // the UI thread only applies finished snapshots. Busy flags coalesce
  // polls that arrive while a fetch is still in flight.
  watcher_ = new QFutureWatcher<DockerSnapshot>(this);
  connect(watcher_, &QFutureWatcher<DockerSnapshot>::finished, this, [this] {
    listBusy_ = false;
    applySnapshot(watcher_->result());
    if (listPending_) {
      listPending_ = false;
      refresh();
    }
  });
  consoleWatcher_ = new QFutureWatcher<QString>(this);
  connect(consoleWatcher_, &QFutureWatcher<QString>::finished, this, [this] {
    consoleBusy_ = false;
    applyConsole(consoleWatcher_->result());
    if (consolePending_) {
      consolePending_ = false;
      rebuildConsole();
    }
  });
  actionWatcher_ = new QFutureWatcher<QString>(this);
  connect(actionWatcher_, &QFutureWatcher<QString>::finished, this, [this] {
    actionBusy_ = false;
    const QString error = actionWatcher_->result();
    if (error.isEmpty()) {
      refresh();
    } else {
      emit toastRequested(error, true);
    }
  });

  applyStyles();
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] { applyStyles(); });
}

void DockerPanel::applyStyles()
{
  const bool glass = backdrop::active();
  const QColor ac = backdrop::accent();
  const QString selectedBg = glass
      ? QStringLiteral("rgba(%1,%2,%3,56)").arg(ac.red()).arg(ac.green()).arg(ac.blue())
      : theme().bgActive.name();
  if (tree_) {
    tree_->setStyleSheet(
        QStringLiteral("QTreeWidget { border: none; outline: none; background: transparent; }"
                       "QTreeWidget::item { padding: 2px 4px; border-radius: 6px; }"
                       "QTreeWidget::item:selected { background: %1; }"
                       "QTreeWidget::branch { background: transparent; }")
            .arg(selectedBg));
  }
  if (auto *dashScroll = findChild<QScrollArea *>(QStringLiteral("dockerDashScroll"))) {
    QPalette sp = dashScroll->palette();
    const QColor scrollBg = glass ? QColor(Qt::transparent) : theme().bgContainer;
    sp.setColor(QPalette::Window, scrollBg);
    sp.setColor(QPalette::Base, scrollBg);
    dashScroll->setPalette(sp);
    dashScroll->viewport()->setPalette(sp);
    dashScroll->viewport()->setAutoFillBackground(!glass);
    if (dashHost_) dashHost_->setAutoFillBackground(false);
  }
  if (tabs_) {
    tabs_->setStyleSheet(
        glass
            ? QStringLiteral("QTabWidget::pane { border: none; }"
                             "QTabWidget { background: transparent; }"
                             "QTabBar::tab { background: transparent; color: rgba(255,255,255,166); padding: 5px 12px; }"
                             "QTabBar::tab:selected { color: rgba(255,255,255,235); background: %1; border-radius: 6px 6px 0 0;"
                             " font-weight: 600; }"
                             "QTabBar::tab:hover { color: rgba(255,255,255,235); }")
                  .arg(selectedBg)
            : QStringLiteral("QTabWidget::pane { border: none; border-top: 1px solid %1; }"
                             "QTabWidget { background: transparent; }"
                             "QTabBar::tab { background: transparent; color: %2; padding: 5px 12px; }"
                             "QTabBar::tab:selected { color: %3; background: %4; border-radius: 6px 6px 0 0;"
                             " font-weight: 600; }"
                             "QTabBar::tab:hover { color: %3; }")
                  .arg(theme().borderTertiary.name(), theme().textMuted.name(),
                       theme().textPrimary.name(), selectedBg));
  }
}

void DockerPanel::setWorkspace(const QString &root)
{
  service_.setWorkspaceRoot(root);
  if (auto *label = findChild<QLabel *>(QStringLiteral("dockerRootLabel"))) {
    label->setText(QFontMetrics(uiFont(11)).elidedText(root, Qt::ElideMiddle, 520));
    label->setToolTip(root);
  }
  lastSignature_.clear();
  appliedOnce_ = false;
  refresh();
}

void DockerPanel::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  timer_->start();
  refresh();
}

void DockerPanel::hideEvent(QHideEvent *event)
{
  timer_->stop();
  QWidget::hideEvent(event);
}

void DockerPanel::refresh()
{
  if (listBusy_) {
    listPending_ = true;
    return;
  }
  listBusy_ = true;
  const DockerService service = service_;
  watcher_->setFuture(QtConcurrent::run([service] { return service.list(); }));
}

QString DockerPanel::snapshotSignature(const DockerSnapshot &snapshot) const
{
  QString sig = snapshot.available ? QStringLiteral("ok") : QStringLiteral("err");
  sig += QLatin1Char('|') + snapshot.error + QLatin1Char('|') + snapshot.root;
  for (const DockerContainer &c : snapshot.containers) {
    // Omit volatile uptime text (`c.status`, e.g. "Up 3 seconds") so polling
    // doesn't tear down and rebuild the entire container tree every 3s.
    sig += QLatin1Char('|') + c.id + QLatin1Char(',') + c.name + QLatin1Char(',') + c.image
        + QLatin1Char(',') + c.state + QLatin1Char(',')
        + c.project + QLatin1Char(',') + c.service + QLatin1Char(',')
        + c.ports.join(QLatin1Char('+')) + QLatin1Char(',') + QString::number(c.created);
  }
  for (const DockerVolume &v : snapshot.volumes)
    sig += QLatin1Char('|') + v.name + QLatin1Char(',') + v.driver;
  for (const DockerImage &i : snapshot.images)
    sig += QLatin1Char('|') + i.id + QLatin1Char(',') + i.repository + QLatin1Char(':') + i.tag
        + QLatin1Char(',') + i.size;
  for (const DockerNetwork &n : snapshot.networks)
    sig += QLatin1Char('|') + n.id + QLatin1Char(',') + n.name + QLatin1Char(',') + n.driver;
  sig += QLatin1Char('|') + snapshot.projects.join(QLatin1Char(','));
  return sig;
}

void DockerPanel::applySnapshot(const DockerSnapshot &snapshot)
{
  snapshot_ = snapshot;
  if (statusDot_ && statusLabel_) {
    int running = 0;
    for (const DockerContainer &c : snapshot.containers) {
      if (c.running) ++running;
    }
    QColor labelColor = theme().textMuted;
    QString text;
    if (!snapshot.available) {
      statusDot_->setPixmap(dotPixmap(theme().danger, false, devicePixelRatioF()));
      text = QStringLiteral("Docker unavailable");
      labelColor = theme().danger;
    } else if (running > 0) {
      statusDot_->setPixmap(dotPixmap(theme().success, true, devicePixelRatioF()));
      text = QStringLiteral("%1 of %2 running").arg(running).arg(snapshot.containers.size());
      labelColor = theme().textSecondary;
    } else if (!snapshot.containers.isEmpty()) {
      statusDot_->setPixmap(dotPixmap(theme().textTertiary, false, devicePixelRatioF()));
      text = QStringLiteral("All stopped (%1)").arg(snapshot.containers.size());
    } else {
      statusDot_->setPixmap(dotPixmap(theme().textTertiary, false, devicePixelRatioF()));
      text = QStringLiteral("No containers");
    }
    statusLabel_->setText(text);
    QPalette palette = statusLabel_->palette();
    palette.setColor(QPalette::WindowText, labelColor);
    palette.setColor(QPalette::Text, labelColor);
    palette.setColor(QPalette::ButtonText, labelColor);
    statusLabel_->setPalette(palette);
  }
  const QString sig = snapshotSignature(snapshot);
  const bool unchanged = appliedOnce_ && sig == lastSignature_;
  lastSignature_ = sig;
  appliedOnce_ = true;
  if (unchanged) {
    // Nothing to redraw; logs may still have grown while states stayed put.
    if (tabs_->currentIndex() == 1) rebuildConsole();
    return;
  }
  rebuildTree();
  rebuildDashboard();
  if (tabs_->currentIndex() == 1) rebuildConsole();
}

void DockerPanel::selectKind(SelKind kind, const QString &key)
{
  selKind_ = kind;
  selProject_.clear();
  selContainerId_.clear();
  selSection_.clear();
  if (kind == SelKind::Project) selProject_ = key;
  else if (kind == SelKind::Container) selContainerId_ = key;
  else if (kind == SelKind::Section) selSection_ = key;
  rebuildDashboard();
  rebuildConsole();
}

namespace {

QTreeWidgetItem *treeItem(QTreeWidget *tree, QTreeWidgetItem *parent, const QString &text,
                          const QString &kind, const QString &key)
{
  auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
  item->setText(0, text);
  item->setData(0, kKindRole, kind);
  item->setData(0, kKeyRole, key);
  return item;
}

} // namespace

void DockerPanel::rebuildTree()
{
  const SelKind savedKind = selKind_;
  const QString savedKey = selKind_ == SelKind::Project ? selProject_
      : selKind_ == SelKind::Container ? selContainerId_
      : selKind_ == SelKind::Section ? selSection_ : QString();
  tree_->clear();

  auto *root = treeItem(tree_, nullptr, QStringLiteral("Docker"), QStringLiteral("root"), QString());
  root->setFont(0, uiFont(12, QFont::DemiBold));
  root->setIcon(0, QIcon(iconPixmap(QStringLiteral("docker"), 16, theme().accent, devicePixelRatioF())));
  root->setExpanded(true);

  if (!snapshot_.available) {
    auto *err = treeItem(tree_, root, snapshot_.error.isEmpty()
                                          ? QStringLiteral("Docker is not available")
                                          : snapshot_.error,
                         QStringLiteral("none"), QString());
    err->setForeground(0, theme().danger);
    err->setIcon(0, QIcon(iconPixmap(QStringLiteral("circle-alert"), 14, theme().danger,
                                    devicePixelRatioF())));
    return;
  }

  for (const QString &project : snapshot_.projects) {
    int running = 0;
    int total = 0;
    for (const DockerContainer &c : snapshot_.containers) {
      if (c.project != project) continue;
      ++total;
      if (c.running) ++running;
    }
    auto *node = treeItem(tree_, root,
                          QStringLiteral("Docker-compose: %1  (%2/%3)").arg(project).arg(running).arg(total),
                          QStringLiteral("project"), project);
    node->setFont(0, uiFont(12, QFont::DemiBold));
    node->setForeground(0, theme().textPrimary);
    node->setIcon(0, QIcon(iconPixmap(QStringLiteral("folder-open"), 15, theme().accent,
                                     devicePixelRatioF())));
    node->setExpanded(true);
    for (const DockerContainer &c : snapshot_.containers) {
      if (c.project != project) continue;
      auto *child = treeItem(tree_, node,
                             c.service.isEmpty() ? c.name : c.service,
                             QStringLiteral("container"), c.id);
      child->setIcon(0, QIcon(dotPixmap(c.running ? theme().success : theme().textTertiary,
                                        c.running, devicePixelRatioF())));
      child->setForeground(0, c.running ? theme().textPrimary : theme().textMuted);
      child->setToolTip(0, c.name + QStringLiteral(" · ") + c.image);
    }
  }

  const auto section = [this, root](const QString &name, const QString &key, int count) {
    auto *item = treeItem(tree_, root, QStringLiteral("%1  ·  %2").arg(name).arg(count),
                          QStringLiteral("section"), key);
    item->setFont(0, uiFont(12, QFont::DemiBold));
    item->setForeground(0, theme().textSecondary);
    const QString icon = key == QStringLiteral("images")     ? QStringLiteral("image")
        : key == QStringLiteral("networks")                  ? QStringLiteral("globe")
        : key == QStringLiteral("volumes")                   ? QStringLiteral("save")
                                                             : QStringLiteral("grid");
    item->setIcon(0, QIcon(iconPixmap(icon, 15, theme().textTertiary, devicePixelRatioF())));
    item->setExpanded(true);
    return item;
  };
  auto *containers = section(QStringLiteral("Containers"), QStringLiteral("containers"),
                             snapshot_.containers.size());
  for (const DockerContainer &c : snapshot_.containers) {
    auto *child = treeItem(tree_, containers, c.name, QStringLiteral("container"), c.id);
    child->setIcon(0, QIcon(dotPixmap(c.running ? theme().success : theme().textTertiary,
                                      c.running, devicePixelRatioF())));
    child->setForeground(0, c.running ? theme().textPrimary : theme().textMuted);
    child->setToolTip(0, c.image);
  }
  auto *images = section(QStringLiteral("Images"), QStringLiteral("images"), snapshot_.images.size());
  for (const DockerImage &image : snapshot_.images) {
    auto *child = treeItem(tree_, images,
                           image.repository + QLatin1Char(':') + image.tag,
                           QStringLiteral("section"), QStringLiteral("images"));
    child->setIcon(0, QIcon(iconPixmap(QStringLiteral("image"), 13, theme().textMuted,
                                      devicePixelRatioF())));
    child->setForeground(0, theme().textSecondary);
    child->setToolTip(0, image.size);
  }
  auto *networks = section(QStringLiteral("Networks"), QStringLiteral("networks"), snapshot_.networks.size());
  for (const DockerNetwork &network : snapshot_.networks) {
    auto *child = treeItem(tree_, networks, network.name, QStringLiteral("section"),
                           QStringLiteral("networks"));
    child->setIcon(0, QIcon(iconPixmap(QStringLiteral("globe"), 13, theme().textMuted,
                                      devicePixelRatioF())));
    child->setForeground(0, theme().textSecondary);
    child->setToolTip(0, network.driver);
  }
  auto *volumes = section(QStringLiteral("Volumes"), QStringLiteral("volumes"), snapshot_.volumes.size());
  for (const DockerVolume &volume : snapshot_.volumes) {
    auto *child = treeItem(tree_, volumes, volume.name, QStringLiteral("section"),
                           QStringLiteral("volumes"));
    child->setIcon(0, QIcon(iconPixmap(QStringLiteral("save"), 13, theme().textMuted,
                                      devicePixelRatioF())));
    child->setForeground(0, theme().textSecondary);
    child->setToolTip(0, volume.driver);
  }

  // Restore selection by kind+key. Signals are blocked so restoring does
  // not re-enter selectKind() and rebuild the dashboard a second time
  // (applySnapshot rebuilds once, for the already-current selection).
  tree_->blockSignals(true);
  const QString wantKind = savedKind == SelKind::Project ? QStringLiteral("project")
      : savedKind == SelKind::Container ? QStringLiteral("container")
      : savedKind == SelKind::Section ? QStringLiteral("section") : QString();
  if (!wantKind.isEmpty()) {
    bool found = false;
    const std::function<void(QTreeWidgetItem *)> restore = [&](QTreeWidgetItem *item) {
      if (!item || found) return;
      for (int i = 0; i < item->childCount() && !found; ++i) {
        QTreeWidgetItem *child = item->child(i);
        if (child->data(0, kKindRole).toString() == wantKind
            && child->data(0, kKeyRole).toString() == savedKey) {
          tree_->setCurrentItem(child);
          found = true;
          return;
        }
        restore(child);
      }
    };
    restore(root);
  }
  tree_->blockSignals(false);
}

QWidget *DockerPanel::makeComposeHeader(const QString &project, int running, int total)
{
  auto *card = new AccentCard(dashHost_);
  auto *layout = new QHBoxLayout(card);
  layout->setContentsMargins(14, 10, 10, 10);
  layout->setSpacing(10);
  layout->addWidget(new IconChip(QStringLiteral("folder-open"), ChipTone::Primary, 28, card), 0,
                    Qt::AlignVCenter);
  auto *title = makeLabel(QStringLiteral("Docker-compose: %1").arg(project), theme().textPrimary,
                          uiFont(13, QFont::DemiBold), card);
  layout->addWidget(title);
  layout->addWidget(makeLabel(QStringLiteral("Running: (%1/%2)").arg(running).arg(total),
                              theme().textSecondary, uiFont(12), card));
  layout->addStretch(1);
  const auto addButton = [this, card, layout, project](const QString &text, const QString &action) {
    auto *button = new PillButton(text, QString(), card);
    connect(button, &QAbstractButton::clicked, this, [this, project, action] {
      doComposeAction(project, action);
    });
    layout->addWidget(button);
  };
  addButton(QStringLiteral("Up"), QStringLiteral("up"));
  addButton(QStringLiteral("Restart"), QStringLiteral("restart"));
  addButton(QStringLiteral("Stop"), QStringLiteral("stop"));
  addButton(QStringLiteral("Down"), QStringLiteral("down"));
  return card;
}

QWidget *DockerPanel::makeContainerCard(const DockerContainer &container)
{
  auto *card = new ContainerCard(dashHost_);
  auto *layout = new QHBoxLayout(card);
  layout->setContentsMargins(14, 10, 10, 10);
  layout->setSpacing(10);

  auto *dot = new QLabel(card);
  dot->setFixedSize(12, 12);
  dot->setPixmap(dotPixmap(container.running ? theme().success : theme().textTertiary,
                           container.running, devicePixelRatioF()));
  layout->addWidget(dot, 0, Qt::AlignVCenter);

  auto *texts = new QWidget(card);
  auto *textLayout = new QVBoxLayout(texts);
  textLayout->setContentsMargins(0, 0, 0, 0);
  textLayout->setSpacing(2);
  const QString displayName = container.service.isEmpty() ? container.name : container.service;
  auto *nameLabel = makeLabel(displayName, theme().textPrimary, uiFont(13, QFont::DemiBold), texts);
  textLayout->addWidget(nameLabel);
  QString sub = container.image;
  if (!container.ports.isEmpty()) sub += QStringLiteral(" · ") + container.ports.join(QStringLiteral("  "));
  if (!container.status.isEmpty()) sub += QStringLiteral(" · ") + container.status;
  auto *subLabel = makeLabel(sub, theme().textMuted, codeFont(10.5), texts);
  subLabel->setToolTip(container.name);
  textLayout->addWidget(subLabel);
  layout->addWidget(texts, 1);

  auto *statePill = new StatePill(container.state.toUpper(),
                                  container.running ? theme().success : theme().textTertiary, card);
  layout->addWidget(statePill, 0, Qt::AlignVCenter);

  struct Action { QString name; QString icon; QString tip; bool danger; };
  const QVector<Action> actions{
      {QStringLiteral("start"), QStringLiteral("play"), QStringLiteral("Start"), false},
      {QStringLiteral("stop"), QStringLiteral("stop"), QStringLiteral("Stop"), false},
      {QStringLiteral("restart"), QStringLiteral("refresh"), QStringLiteral("Restart"), false},
      {QStringLiteral("logs"), QStringLiteral("terminal"), QStringLiteral("Logs"), false},
      {QStringLiteral("remove"), QStringLiteral("trash"), QStringLiteral("Remove"), true},
  };
  for (const Action &action : actions) {
    auto *button = new IconButton(action.icon, 12, card);
    button->setFixedSize(24, 24);
    button->setRadius(6);
    button->setTone(action.danger ? Tone::Danger : Tone::Muted);
    button->setToolTip(action.tip);
    const QString containerId = container.id;
    const QString actionName = action.name;
    const QString containerName = container.name;
    connect(button, &QAbstractButton::clicked, this, [this, containerId, actionName, containerName] {
      if (actionName == QStringLiteral("logs")) {
        selectKind(SelKind::Container, containerId);
        tabs_->setCurrentIndex(1);
        return;
      }
      if (actionName == QStringLiteral("remove")) {
        const bool confirmed = glassConfirm(this, QStringLiteral("Remove container"),
                                            QStringLiteral("Remove container %1? Its volumes are kept.")
                                                .arg(containerName),
                                            QStringLiteral("Remove"), true);
        if (!confirmed) return;
      }
      doContainerAction(containerId, actionName);
    });
    layout->addWidget(button, 0, Qt::AlignVCenter);
  }
  return card;
}

void DockerPanel::rebuildDashboard()
{
  while (QLayoutItem *item = dashLayout_->takeAt(1)) {
    if (QWidget *widget = item->widget()) widget->deleteLater();
    delete item;
  }
  dashLayout_->addStretch(1);
  const auto insert = [this](QWidget *widget, int index) { dashLayout_->insertWidget(index, widget); };

  if (!snapshot_.available) {
    dashTitle_->setText(QStringLiteral("Docker"));
    insert(makeEmptyState(dashHost_, QStringLiteral("circle-alert"), ChipTone::Danger,
                          QStringLiteral("Docker is not available"),
                          (snapshot_.error.isEmpty() ? QStringLiteral("Docker is not available")
                                                     : snapshot_.error)
                              + QStringLiteral("  ·  Check that the Docker daemon is running, then refresh.")),
           1);
    return;
  }

  if (selKind_ == SelKind::Project && !selProject_.isEmpty()) {
    int running = 0;
    int total = 0;
    for (const DockerContainer &c : snapshot_.containers) {
      if (c.project != selProject_) continue;
      ++total;
      if (c.running) ++running;
    }
    dashTitle_->setText(QStringLiteral("Docker-compose: %1").arg(selProject_));
    insert(makeComposeHeader(selProject_, running, total), 1);
    int at = 2;
    for (const DockerContainer &c : snapshot_.containers) {
      if (c.project != selProject_) continue;
      insert(makeContainerCard(c), at++);
    }
    if (at == 2) {
      insert(makeEmptyState(dashHost_, QStringLiteral("docker"), ChipTone::Muted,
                            QStringLiteral("No containers yet"),
                            QStringLiteral("Services from this compose project will appear here once started.")),
             2);
    }
    return;
  }

  if (selKind_ == SelKind::Container && !selContainerId_.isEmpty()) {
    for (const DockerContainer &c : snapshot_.containers) {
      if (c.id != selContainerId_) continue;
      dashTitle_->setText(c.service.isEmpty() ? c.name : c.service);
      insert(makeContainerCard(c), 1);
      QString detail = QStringLiteral("%1 · %2").arg(c.image, c.state);
      if (!c.ports.isEmpty()) detail += QStringLiteral(" · ") + c.ports.join(QStringLiteral("  "));
      if (!c.project.isEmpty()) detail += QStringLiteral(" · project ") + c.project;
      insert(makeLabel(detail, theme().textMuted, codeFont(10.5), dashHost_), 2);
      return;
    }
  }

  if (selKind_ == SelKind::Section) {
    const QStringList names{QStringLiteral("containers"), QStringLiteral("images"),
                            QStringLiteral("networks"), QStringLiteral("volumes")};
    if (names.contains(selSection_)) {
      dashTitle_->setText(QStringLiteral("%1").arg(selSection_).replace(0, 1, selSection_.left(1).toUpper()));
      int at = 1;
      const QString rowIcon = selSection_ == QStringLiteral("images")     ? QStringLiteral("image")
          : selSection_ == QStringLiteral("networks")                     ? QStringLiteral("globe")
          : selSection_ == QStringLiteral("volumes")                      ? QStringLiteral("save")
                                                                          : QStringLiteral("grid");
      const ChipTone rowTone = (selSection_ == QStringLiteral("images")
                                || selSection_ == QStringLiteral("networks"))
          ? ChipTone::Info : ChipTone::Muted;
      const auto addRow = [&](const QString &main, const QString &sub) {
        auto *row = new ContainerCard(dashHost_);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(14, 8, 10, 8);
        layout->setSpacing(10);
        layout->addWidget(new IconChip(rowIcon, rowTone, 24, row), 0, Qt::AlignVCenter);
        layout->addWidget(makeLabel(main, theme().textPrimary, uiFont(12, QFont::Medium), row));
        layout->addWidget(makeLabel(sub, theme().textMuted, codeFont(10.5), row), 1);
        insert(row, at++);
      };
      if (selSection_ == QStringLiteral("containers")) {
        for (const DockerContainer &c : snapshot_.containers)
          addRow(c.name, c.image + QStringLiteral(" · ") + c.state);
      } else if (selSection_ == QStringLiteral("images")) {
        for (const DockerImage &i : snapshot_.images)
          addRow(i.repository + QLatin1Char(':') + i.tag, i.size);
      } else if (selSection_ == QStringLiteral("networks")) {
        for (const DockerNetwork &n : snapshot_.networks) addRow(n.name, n.driver);
      } else {
        for (const DockerVolume &v : snapshot_.volumes) addRow(v.name, v.driver);
      }
      if (at == 1) {
        const QString emptyTitle = selSection_ == QStringLiteral("images")     ? QStringLiteral("No images")
            : selSection_ == QStringLiteral("networks")                        ? QStringLiteral("No networks")
            : selSection_ == QStringLiteral("volumes")                         ? QStringLiteral("No volumes")
                                                                               : QStringLiteral("No containers");
        const QString emptyDesc = selSection_ == QStringLiteral("images")
            ? QStringLiteral("Images used by this project's containers appear here.")
            : selSection_ == QStringLiteral("networks")
            ? QStringLiteral("Compose networks for this project appear here.")
            : selSection_ == QStringLiteral("volumes")
            ? QStringLiteral("Volumes belonging to this project appear here.")
            : QStringLiteral("Containers belonging to this project appear here.");
        insert(makeEmptyState(dashHost_, rowIcon, rowTone, emptyTitle, emptyDesc), 1);
      }
      return;
    }
  }

  dashTitle_->setText(QStringLiteral("Docker"));
  {
    int running = 0;
    for (const DockerContainer &c : snapshot_.containers) {
      if (c.running) ++running;
    }
    auto *stats = new QWidget(dashHost_);
    auto *statsLayout = new QHBoxLayout(stats);
    statsLayout->setContentsMargins(0, 0, 0, 0);
    statsLayout->setSpacing(8);
    statsLayout->addWidget(
        makeStatCard(stats, QStringLiteral("grid"), ChipTone::Primary,
                     QString::number(snapshot_.containers.size()), QStringLiteral("Containers"),
                     snapshot_.containers.isEmpty() ? QString()
                                                     : QStringLiteral("%1 running").arg(running)),
        1);
    statsLayout->addWidget(makeStatCard(stats, QStringLiteral("image"), ChipTone::Info,
                                        QString::number(snapshot_.images.size()),
                                        QStringLiteral("Images"), QString()),
                           1);
    statsLayout->addWidget(makeStatCard(stats, QStringLiteral("globe"), ChipTone::Info,
                                        QString::number(snapshot_.networks.size()),
                                        QStringLiteral("Networks"), QString()),
                           1);
    statsLayout->addWidget(makeStatCard(stats, QStringLiteral("save"), ChipTone::Muted,
                                        QString::number(snapshot_.volumes.size()),
                                        QStringLiteral("Volumes"), QString()),
                           1);
    insert(stats, 1);
  }
  if (snapshot_.containers.isEmpty()) {
    insert(makeEmptyState(dashHost_, QStringLiteral("docker"), ChipTone::Muted,
                          QStringLiteral("No containers yet"),
                          QStringLiteral("No containers belong to this project. Agents create them "
                                         "with normal docker commands and they appear here.")),
           2);
  } else {
    int at = 2;
    for (const DockerContainer &c : snapshot_.containers) insert(makeContainerCard(c), at++);
  }
}

void DockerPanel::rebuildConsole()
{
  if (consoleTarget_) {
    QString label = QStringLiteral("Logs · all containers");
    if (selKind_ == SelKind::Container && !selContainerId_.isEmpty()) {
      label = QStringLiteral("Logs · %1").arg(selContainerId_);
      for (const DockerContainer &c : snapshot_.containers) {
        if (c.id == selContainerId_) {
          label = QStringLiteral("Logs · %1").arg(c.service.isEmpty() ? c.name : c.service);
          break;
        }
      }
    } else if (selKind_ == SelKind::Project && !selProject_.isEmpty()) {
      label = QStringLiteral("Logs · Docker-compose: %1").arg(selProject_);
    }
    consoleTarget_->setText(label);
  }
  if (consoleBusy_) {
    consolePending_ = true;
    return;
  }

  QVector<ConsoleTarget> targets;
  const auto add = [&targets](const DockerContainer &c) {
    targets.append(ConsoleTarget{c, int(targets.size())});
  };
  if (selKind_ == SelKind::Container && !selContainerId_.isEmpty()) {
    for (const DockerContainer &c : snapshot_.containers) {
      if (c.id == selContainerId_) add(c);
    }
  } else if (selKind_ == SelKind::Project && !selProject_.isEmpty()) {
    for (const DockerContainer &c : snapshot_.containers) {
      if (c.project == selProject_) add(c);
    }
  } else {
    for (const DockerContainer &c : snapshot_.containers) add(c);
  }

  // Theme colours are sampled here (UI thread) and shipped to the worker;
  // theme() itself must not be called off-thread.
  const std::array<QColor, 5> palette{theme().accent, theme().success, theme().warning,
                                      theme().info, theme().primary};
  const QColor danger = theme().danger;
  const QColor muted = theme().textMuted;
  const DockerService service = service_;

  consoleBusy_ = true;
  consoleWatcher_->setFuture(QtConcurrent::run([service, targets, palette, danger, muted] {
    QString html;
    for (const ConsoleTarget &target : targets) {
      const DockerContainer &c = target.container;
      QString error;
      const QString text = service.logs(c.id, 200, &error);
      if (!error.isEmpty()) {
        html += QStringLiteral("<p style=\"color:%1\">%2</p>")
                    .arg(danger.name(), error.toHtmlEscaped());
        continue;
      }
      const QString label = c.service.isEmpty() ? c.name : c.service;
      const QString color = palette[target.colorIndex % 5].name();
      for (const QString &line : text.split(QLatin1Char('\n'))) {
        if (line.isEmpty()) continue;
        html += QStringLiteral("<span style=\"color:%1;font-weight:600\">%2</span>: %3<br>")
                    .arg(color, label.toHtmlEscaped(), line.toHtmlEscaped());
      }
    }
    if (html.isEmpty()) {
      html = QStringLiteral("<span style=\"color:%1\">No logs yet. Select a container or compose project.</span>")
                 .arg(muted.name());
    }
    return html;
  }));
}

void DockerPanel::applyConsole(const QString &html)
{
  if (html == lastConsoleHtml_) return;
  const bool atBottom = !console_->verticalScrollBar()
      || console_->verticalScrollBar()->value() >= console_->verticalScrollBar()->maximum() - 4;
  lastConsoleHtml_ = html;
  console_->setHtml(html);
  if (atBottom) {
    if (auto *bar = console_->verticalScrollBar()) bar->setValue(bar->maximum());
  }
}

void DockerPanel::doContainerAction(const QString &id, const QString &action)
{
  if (actionBusy_) return;
  actionBusy_ = true;
  const DockerService service = service_;
  actionWatcher_->setFuture(QtConcurrent::run([service, id, action] {
    QString error;
    service.action(id, action, &error);
    return error;
  }));
}

void DockerPanel::doComposeAction(const QString &project, const QString &action)
{
  if (actionBusy_) return;
  actionBusy_ = true;
  const DockerService service = service_;
  actionWatcher_->setFuture(QtConcurrent::run([service, project, action] {
    QString error;
    service.composeAction(project, action, &error);
    return error;
  }));
}

void DockerPanel::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  if (!backdrop::surface(this, painter, QRectF(rect()), 0, backdrop::Level::Panel)) {
    painter.fillRect(rect(), t.bgContainer);
    painter.setPen(QPen(t.borderTertiary, 1));
    painter.drawLine(0, 0, width(), 0);
    if (head_) {
      const int y = head_->geometry().bottom() + 1;
      painter.drawLine(0, y, width(), y);
    }
  }
  // The resize grip itself is painted by TopResizeHandle.
}

} // namespace lazycoder

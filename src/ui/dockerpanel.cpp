#include "ui/dockerpanel.h"

#include "ui/icons.h"
#include "ui/widgets.h"

#include <QAbstractButton>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QTabWidget>
#include <QTextEdit>
#include <QTimer>
#include <QTreeWidget>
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
    painter.setPen(QPen(underMouse() ? t.alpha(t.accent, 0.45) : t.borderTertiary, 1));
    painter.setBrush(underMouse() ? t.bgHover : t.bgSubtle);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
  }
};

constexpr int kKindRole = Qt::UserRole;
constexpr int kKeyRole = Qt::UserRole + 1;

} // namespace

DockerPanel::DockerPanel(QWidget *parent) : QWidget(parent)
{
  setAutoFillBackground(false);
  setMouseTracking(true);
  repaintOnThemeChange(this);
  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  // Header bar.
  auto *head = new QWidget(this);
  auto *headLayout = new QHBoxLayout(head);
  headLayout->setContentsMargins(12, 6, 8, 6);
  headLayout->setSpacing(8);
  auto *dockerIcon = new QLabel(head);
  dockerIcon->setPixmap(iconPixmap(QStringLiteral("docker"), 16, theme().accent, devicePixelRatioF()));
  headLayout->addWidget(dockerIcon, 0, Qt::AlignVCenter);
  headLayout->addWidget(makeLabel(QStringLiteral("Docker"), theme().textPrimary,
                                  uiFont(12, QFont::DemiBold), head), 0, Qt::AlignVCenter);
  auto *rootLabel = makeLabel(service_.workspaceRoot(), theme().textMuted, uiFont(10.5), head);
  rootLabel->setObjectName(QStringLiteral("dockerRootLabel"));
  headLayout->addWidget(rootLabel, 0, Qt::AlignVCenter);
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
    palette.setColor(QPalette::Base, theme().bgSubtle);
    palette.setColor(QPalette::Text, theme().textSecondary);
    palette.setColor(QPalette::WindowText, theme().textSecondary);
    palette.setColor(QPalette::Highlight, theme().bgActive);
    palette.setColor(QPalette::HighlightedText, theme().textPrimary);
    tree_->setPalette(palette);
    tree_->setFont(uiFont(11.5));
  }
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
  tabs_->setStyleSheet(QStringLiteral("QTabWidget::pane { border: none; }"));
  {
    QPalette palette = tabs_->palette();
    palette.setColor(QPalette::Window, theme().bgContainer);
    palette.setColor(QPalette::Base, theme().bgContainer);
    palette.setColor(QPalette::WindowText, theme().textSecondary);
    tabs_->setPalette(palette);
    tabs_->setFont(uiFont(11.5));
  }

  // Dashboard tab: rebuilt scroll content.
  auto *dashScroll = new QScrollArea(tabs_);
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
  tabs_->addTab(dashScroll, QStringLiteral("Dashboard"));

  // Console tab.
  auto *consoleHost = new QWidget(tabs_);
  auto *consoleLayout = new QVBoxLayout(consoleHost);
  consoleLayout->setContentsMargins(0, 0, 0, 0);
  consoleLayout->setSpacing(0);
  console_ = new QTextEdit(consoleHost);
  console_->setReadOnly(true);
  console_->setFrameShape(QFrame::NoFrame);
  console_->setFont(codeFont(10.5));
  console_->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  console_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  {
    QPalette palette = console_->palette();
    palette.setColor(QPalette::Base, theme().codeBg);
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
}

void DockerPanel::setWorkspace(const QString &root)
{
  service_.setWorkspaceRoot(root);
  if (auto *label = findChild<QLabel *>(QStringLiteral("dockerRootLabel"))) label->setText(root);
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
  snapshot_ = service_.list();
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
  root->setFont(0, uiFont(11.5, QFont::DemiBold));
  root->setExpanded(true);

  if (!snapshot_.available) {
    auto *err = treeItem(tree_, root, snapshot_.error.isEmpty()
                                          ? QStringLiteral("Docker is not available")
                                          : snapshot_.error,
                         QStringLiteral("none"), QString());
    err->setForeground(0, theme().danger);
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
    node->setExpanded(true);
    for (const DockerContainer &c : snapshot_.containers) {
      if (c.project != project) continue;
      auto *child = treeItem(tree_, node,
                             c.service.isEmpty() ? c.name : c.service,
                             QStringLiteral("container"), c.id);
      child->setForeground(0, c.running ? theme().textPrimary : theme().textMuted);
      child->setToolTip(0, c.name + QStringLiteral(" · ") + c.image);
    }
  }

  const auto section = [this, root](const QString &name, const QString &key, int count) {
    auto *item = treeItem(tree_, root, QStringLiteral("%1  ·  %2").arg(name).arg(count),
                          QStringLiteral("section"), key);
    item->setExpanded(true);
    return item;
  };
  auto *containers = section(QStringLiteral("Containers"), QStringLiteral("containers"),
                             snapshot_.containers.size());
  for (const DockerContainer &c : snapshot_.containers) {
    auto *child = treeItem(tree_, containers, c.name, QStringLiteral("container"), c.id);
    child->setForeground(0, c.running ? theme().textPrimary : theme().textMuted);
    child->setToolTip(0, c.image);
  }
  auto *images = section(QStringLiteral("Images"), QStringLiteral("images"), snapshot_.images.size());
  for (const DockerImage &image : snapshot_.images) {
    auto *child = treeItem(tree_, images,
                           image.repository + QLatin1Char(':') + image.tag,
                           QStringLiteral("section"), QStringLiteral("images"));
    child->setForeground(0, theme().textSecondary);
    child->setToolTip(0, image.size);
  }
  auto *networks = section(QStringLiteral("Networks"), QStringLiteral("networks"), snapshot_.networks.size());
  for (const DockerNetwork &network : snapshot_.networks) {
    auto *child = treeItem(tree_, networks, network.name, QStringLiteral("section"),
                           QStringLiteral("networks"));
    child->setForeground(0, theme().textSecondary);
    child->setToolTip(0, network.driver);
  }
  auto *volumes = section(QStringLiteral("Volumes"), QStringLiteral("volumes"), snapshot_.volumes.size());
  for (const DockerVolume &volume : snapshot_.volumes) {
    auto *child = treeItem(tree_, volumes, volume.name, QStringLiteral("section"),
                           QStringLiteral("volumes"));
    child->setForeground(0, theme().textSecondary);
    child->setToolTip(0, volume.driver);
  }

  // Restore selection by kind+key.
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
}

QWidget *DockerPanel::makeComposeHeader(const QString &project, int running, int total)
{
  auto *card = new ContainerCard(dashHost_);
  auto *layout = new QHBoxLayout(card);
  layout->setContentsMargins(14, 10, 10, 10);
  layout->setSpacing(10);
  auto *title = makeLabel(QStringLiteral("Docker-compose: %1").arg(project), theme().textPrimary,
                          uiFont(13, QFont::DemiBold), card);
  layout->addWidget(title);
  layout->addWidget(makeLabel(QStringLiteral("Running: (%1/%2)").arg(running).arg(total),
                              theme().textSecondary, uiFont(11.5), card));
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
  dot->setFixedSize(9, 9);
  dot->setPixmap(iconPixmap(container.running ? QStringLiteral("check") : QStringLiteral("close"), 9,
                            container.running ? theme().success : theme().textMuted,
                            devicePixelRatioF()));
  layout->addWidget(dot, 0, Qt::AlignVCenter);

  auto *texts = new QWidget(card);
  auto *textLayout = new QVBoxLayout(texts);
  textLayout->setContentsMargins(0, 0, 0, 0);
  textLayout->setSpacing(2);
  const QString displayName = container.service.isEmpty() ? container.name : container.service;
  auto *nameLabel = makeLabel(displayName, theme().textPrimary, uiFont(12.5, QFont::Medium), texts);
  textLayout->addWidget(nameLabel);
  QString sub = container.image;
  if (!container.ports.isEmpty()) sub += QStringLiteral(" · ") + container.ports.join(QStringLiteral("  "));
  if (!container.status.isEmpty()) sub += QStringLiteral(" · ") + container.status;
  auto *subLabel = makeLabel(sub, theme().textMuted, codeFont(10.5), texts);
  subLabel->setToolTip(container.name);
  textLayout->addWidget(subLabel);
  layout->addWidget(texts, 1);

  auto *stateLabel = makeLabel(container.state.toUpper(),
                               container.running ? theme().success : theme().textTertiary,
                               uiFont(9.5, QFont::DemiBold), card);
  layout->addWidget(stateLabel, 0, Qt::AlignVCenter);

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
        const auto answer = QMessageBox::question(this, QStringLiteral("Remove container"),
                                                  QStringLiteral("Remove container %1? Its volumes are kept.")
                                                      .arg(containerName));
        if (answer != QMessageBox::Yes) return;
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
    insert(makeLabel(snapshot_.error.isEmpty() ? QStringLiteral("Docker is not available")
                                               : snapshot_.error,
                     theme().danger, uiFont(11.5), dashHost_), 1);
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
      const auto addRow = [&](const QString &main, const QString &sub) {
        auto *row = new ContainerCard(dashHost_);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(14, 8, 10, 8);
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
      if (at == 1) insert(makeLabel(QStringLiteral("Nothing here yet."), theme().textMuted, uiFont(11.5), dashHost_), 1);
      return;
    }
  }

  dashTitle_->setText(QStringLiteral("Docker"));
  if (snapshot_.containers.isEmpty()) {
    insert(makeLabel(QStringLiteral("No containers belong to this project. "
                                   "Agents create them with normal docker commands and they appear here."),
                     theme().textMuted, uiFont(11.5), dashHost_), 1);
  } else {
    int at = 1;
    for (const DockerContainer &c : snapshot_.containers) insert(makeContainerCard(c), at++);
  }
}

void DockerPanel::rebuildConsole()
{
  const QColor palette[5] = {theme().accent, theme().success, theme().warning,
                             theme().info, theme().primary};
  QString html;
  const auto appendLogs = [this, &html, &palette](const DockerContainer &c, int colorIndex) {
    QString error;
    const QString text = service_.logs(c.id, 200, &error);
    if (!error.isEmpty()) {
      html += QStringLiteral("<p style=\"color:%1\">%2</p>")
                  .arg(theme().danger.name(), error.toHtmlEscaped());
      return;
    }
    const QString label = c.service.isEmpty() ? c.name : c.service;
    const QString color = palette[colorIndex % 5].name();
    for (const QString &line : text.split(QLatin1Char('\n'))) {
      if (line.isEmpty()) continue;
      html += QStringLiteral("<span style=\"color:%1;font-weight:600\">%2</span>: %3<br>")
                  .arg(color, label.toHtmlEscaped(), line.toHtmlEscaped());
    }
  };

  int colorIndex = 0;
  if (selKind_ == SelKind::Container && !selContainerId_.isEmpty()) {
    for (const DockerContainer &c : snapshot_.containers) {
      if (c.id == selContainerId_) appendLogs(c, colorIndex);
    }
  } else if (selKind_ == SelKind::Project && !selProject_.isEmpty()) {
    for (const DockerContainer &c : snapshot_.containers) {
      if (c.project == selProject_) appendLogs(c, colorIndex++);
    }
  } else {
    for (const DockerContainer &c : snapshot_.containers) appendLogs(c, colorIndex++);
  }

  if (html.isEmpty()) {
    html = QStringLiteral("<span style=\"color:%1\">No logs yet. Select a container or compose project.</span>")
               .arg(theme().textMuted.name());
  }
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
  QString error;
  if (service_.action(id, action, &error)) {
    refresh();
  } else {
    emit toastRequested(error.isEmpty() ? QStringLiteral("Docker action failed") : error, true);
  }
}

void DockerPanel::doComposeAction(const QString &project, const QString &action)
{
  QString error;
  if (service_.composeAction(project, action, &error)) {
    refresh();
  } else {
    emit toastRequested(error.isEmpty() ? QStringLiteral("Compose action failed") : error, true);
  }
}

void DockerPanel::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  painter.fillRect(rect(), t.bgContainer);
  painter.setPen(QPen(t.borderTertiary, 1));
  painter.drawLine(0, 0, width(), 0);
  // Resize grip on the top edge.
  const bool hot = dragging_ || nearTop_;
  painter.setPen(Qt::NoPen);
  painter.setBrush(hot ? t.alpha(t.accent, 0.85) : t.alpha(t.borderStrong, 0.4));
  painter.drawRoundedRect(QRectF(width() / 2.0 - 14, 1, 28, hot ? 3 : 2), 1.5, 1.5);
}

void DockerPanel::mousePressEvent(QMouseEvent *event)
{
  if (event->button() == Qt::LeftButton && event->pos().y() <= 8) {
    dragging_ = true;
    dragStartY_ = int(event->globalPosition().y());
    dragStartH_ = height();
    grabMouse();
    update();
    return;
  }
  QWidget::mousePressEvent(event);
}

void DockerPanel::mouseMoveEvent(QMouseEvent *event)
{
  const int gy = int(event->globalPosition().y());
  if (dragging_) {
    setFixedHeight(qBound(160, dragStartH_ + (dragStartY_ - gy), 800));
    update();
    return;
  }
  const bool near = event->pos().y() <= 8;
  if (near != nearTop_) {
    nearTop_ = near;
    setCursor(near ? Qt::SizeVerCursor : Qt::ArrowCursor);
    update();
  }
}

void DockerPanel::mouseReleaseEvent(QMouseEvent *event)
{
  if (dragging_) {
    dragging_ = false;
    releaseMouse();
    update();
    emit heightChanged(height());
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

} // namespace lazycoder

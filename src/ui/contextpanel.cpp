#include "ui/contextpanel.h"

#include "platform/workspace.h"
#include "core/diff.h"
#include "ui/codeeditor.h"
#include "ui/filepreview.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QHeaderView>
#include <QMouseEvent>
#include <QShortcut>
#include <QShowEvent>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QEvent>
#include <QSet>
#include <QSplitter>
#include <QSyntaxHighlighter>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace lazycoder {

namespace {

class ChangeLink : public QAbstractButton {
public:
  explicit ChangeLink(const Change &change, QWidget *parent = nullptr) : QAbstractButton(parent), change_(change)
  {
    setFixedHeight(22);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setToolTip(change.path);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (underMouse()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.bgHover);
      painter.drawRoundedRect(rect(), 4, 4);
    }
    painter.setFont(codeFont(10));
    painter.setPen(change_.reverted ? t.textMuted : t.textSecondary);
    painter.drawText(QRectF(4, 0, width() - 12, height()), Qt::AlignVCenter | Qt::AlignLeft,
                     QFontMetrics(codeFont(10)).elidedText(
                         (change_.reverted ? QStringLiteral("↺ ") : QStringLiteral("± ")) + change_.path,
                         Qt::ElideMiddle, width() - 12));
  }

private:
  Change change_;
};

// .context-tab: 28px pill, dirty dot, elided label, 14px close glyph.
class ContextTabButton : public QWidget {
public:
  ContextTabButton(const QString &label, bool active, bool dirty, QWidget *parent = nullptr)
      : QWidget(parent), label_(label), active_(active), dirty_(dirty)
  {
    setFixedHeight(28);
    setMaximumWidth(190);
    setMinimumWidth(36);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setToolTip(label_);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
  }

  std::function<void()> onActivate;
  std::function<void()> onClose;

  static constexpr int kCloseSize = 14;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (active_) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.bgContainer);
      painter.drawRoundedRect(rect().adjusted(0, 1, 0, -1), 6, 6);
    } else if (underMouse()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.bgHover);
      painter.drawRoundedRect(rect().adjusted(0, 1, 0, -1), 6, 6);
    }
    int x = 8;
    if (dirty_) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.warning);
      painter.drawEllipse(QPointF(x + 2.5, height() / 2.0), 2.5, 2.5);
      x += 11;
    }
    const int closeX = width() - 6 - kCloseSize;
    const QFont font = uiFont(10.5);
    painter.setFont(font);
    painter.setPen(active_ ? t.textPrimary : t.textTertiary);
    const QString shown = QFontMetrics(font).elidedText(
        label_, Qt::ElideRight, qMax(8, closeX - 4 - x));
    painter.drawText(QRectF(x, 0, qMax(0, closeX - 4 - x), height()),
                     Qt::AlignVCenter | Qt::AlignLeft, shown);
    const bool closeHover = underMouse()
        && QRectF(closeX, (height() - kCloseSize) / 2.0, kCloseSize, kCloseSize).contains(
               mapFromGlobal(QCursor::pos()));
    if (closeHover) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.bgActive);
      painter.drawRoundedRect(QRectF(closeX, (height() - kCloseSize) / 2.0, kCloseSize, kCloseSize), 3, 3);
    }
    paintIcon(painter, QStringLiteral("close"),
              QRectF(closeX + 2, (height() - 10) / 2.0, 10, 10),
              closeHover ? t.textPrimary : t.textMuted);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    const int closeX = width() - 6 - kCloseSize;
    const QRectF closeRect(closeX, (height() - kCloseSize) / 2.0, kCloseSize, kCloseSize);
    if (event->button() == Qt::MiddleButton) {
      if (onClose) onClose();
      event->accept();
      return;
    }
    if (event->button() == Qt::LeftButton) {
      if (closeRect.contains(event->position()) && onClose) {
        onClose();
      } else if (onActivate) {
        onActivate();
      }
      event->accept();
    }
  }

private:
  QString label_;
  bool active_ = false;
  bool dirty_ = false;
};

QLabel *makeLabel(const QString &text, const QColor &color, const QFont &font)
{
  auto *label = new QLabel(text);
  label->setFont(font);
  label->setWordWrap(true);
  QPalette palette;
  palette.setColor(QPalette::WindowText, color);
  label->setPalette(palette);
  return label;
}

} // namespace

// ------------------------------------------------------------------ DockerRow
class ContextPanel::DockerRow : public QWidget {
public:
  explicit DockerRow(const DockerContainer &container, QWidget *parent = nullptr)
      : QWidget(parent), container_(container)
  {
    setFixedHeight(56);
    setAttribute(Qt::WA_Hover);
    setToolTip(container.name);

    struct Action { QString name; QString icon; QString tip; bool danger; };
    const QVector<Action> actions{
        {QStringLiteral("start"), QStringLiteral("play"), QStringLiteral("Start"), false},
        {QStringLiteral("stop"), QStringLiteral("stop"), QStringLiteral("Stop"), false},
        {QStringLiteral("restart"), QStringLiteral("refresh"), QStringLiteral("Restart"), false},
        {QStringLiteral("logs"), QStringLiteral("terminal"), QStringLiteral("Logs"), false},
        {QStringLiteral("remove"), QStringLiteral("trash"), QStringLiteral("Remove"), true},
    };
    for (const Action &action : actions) {
      auto *button = new IconButton(action.icon, 11, this);
      button->setFixedSize(22, 22);
      button->setRadius(6);
      button->setTone(action.danger ? Tone::Danger : Tone::Muted);
      button->setToolTip(action.tip);
      button->hide();
      connect(button, &QAbstractButton::clicked, this, [this, name = action.name] {
        if (name == QStringLiteral("logs")) { if (onLogs) onLogs(container_.id); return; }
        if (name == QStringLiteral("remove")) {
          const auto answer = QMessageBox::question(this, QStringLiteral("Remove container"),
                                                   QStringLiteral("Remove container %1? Its volumes are kept.")
                                                       .arg(container_.name));
          if (answer != QMessageBox::Yes) return;
        }
        if (onAction) onAction(container_.id, name);
      });
      buttons_.append(button);
    }
    layoutButtons();
    repaintOnThemeChange(this);
  }

  void setContainer(const DockerContainer &container)
  {
    container_ = container;
    QWidget::update();
  }

  std::function<void(const QString &, const QString &)> onAction;
  std::function<void(const QString &)> onLogs;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    // Card surface: subtle at rest, hover wash + accent border on hover.
    painter.setPen(QPen(underMouse() ? t.alpha(t.accent, 0.45) : t.borderTertiary, 1));
    painter.setBrush(underMouse() ? t.bgHover : t.bgSubtle);
    painter.drawRoundedRect(rect().adjusted(0.5, 1.5, -0.5, -1.5), 8, 8);

    if (container_.running) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.success);
      painter.drawEllipse(QPointF(11, 17), 3.5, 3.5);
    } else {
      painter.setPen(QPen(t.textMuted, 1.4));
      painter.setBrush(Qt::NoBrush);
      painter.drawEllipse(QPointF(11, 17), 3.5, 3.5);
    }

    const QFont nameFont = uiFont(12, QFont::Medium);
    painter.setFont(nameFont);
    painter.setPen(t.textPrimary);
    const int actionsWidth = 5 * 24;
    const QRectF nameRect(20, 8, width() - 20 - actionsWidth - 8, 18);
    painter.drawText(nameRect, Qt::AlignVCenter | Qt::AlignLeft,
                     QFontMetrics(nameFont).elidedText(container_.name, Qt::ElideRight, int(nameRect.width())));

    // State pill tinted by status: green running, amber created/paused,
    // neutral stopped.
    const QFont pillFont = uiFont(8.5, QFont::DemiBold);
    const QString state = container_.state.toUpper();
    const int pillWidth = QFontMetrics(pillFont).horizontalAdvance(state) + 12;
    const QRectF pill(width() - actionsWidth - pillWidth - 8, 10, pillWidth, 15);
    const bool warningState = container_.state == QStringLiteral("created")
        || container_.state == QStringLiteral("paused");
    const QColor pillColor = container_.running ? t.success
                             : warningState     ? t.warning
                                                : t.textTertiary;
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.alpha(pillColor, 0.16));
    painter.drawRoundedRect(pill, 7, 7);
    painter.setFont(pillFont);
    painter.setPen(pillColor);
    painter.drawText(pill, Qt::AlignCenter, state);

    painter.setFont(codeFont(9.5));
    painter.setPen(t.textMuted);
    const QString sub = container_.image + (container_.ports.isEmpty()
        ? QString()
        : QStringLiteral(" · ") + container_.ports.join(QLatin1Char(' ')));
    painter.drawText(QRectF(20, 30, width() - 28, 15), Qt::AlignVCenter | Qt::AlignLeft,
                     QFontMetrics(codeFont(9.5)).elidedText(sub, Qt::ElideRight, width() - 28));
  }

  void enterEvent(QEnterEvent *) override
  {
    for (auto *button : buttons_) button->show();
  }
  void leaveEvent(QEvent *) override
  {
    for (auto *button : buttons_) button->hide();
  }
  void resizeEvent(QResizeEvent *) override { layoutButtons(); }

private:
  void layoutButtons()
  {
    int x = width() - 8 - 5 * 24;
    for (auto *button : buttons_) {
      button->move(x, 17);
      x += 24;
    }
  }

  DockerContainer container_;
  QVector<IconButton *> buttons_;
};

// ------------------------------------------------------------------ VolumeRow
class ContextPanel::VolumeRow : public QWidget {
public:
  explicit VolumeRow(const DockerVolume &volume, QWidget *parent = nullptr)
      : QWidget(parent), volume_(volume)
  {
    setFixedHeight(38);
    setToolTip(volume.mountpoint);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    paintIcon(painter, QStringLiteral("files"), QRectF(9, 13, 12, 12), t.textTertiary);
    painter.setFont(uiFont(11));
    painter.setPen(t.textPrimary);
    painter.drawText(QRectF(28, 4, width() - 36, 16), Qt::AlignVCenter | Qt::AlignLeft,
                     QFontMetrics(uiFont(11)).elidedText(volume_.name, Qt::ElideMiddle, width() - 36));
    painter.setFont(uiFont(9));
    painter.setPen(t.textMuted);
    painter.drawText(QRectF(28, 20, width() - 36, 13), Qt::AlignVCenter | Qt::AlignLeft,
                     QFontMetrics(uiFont(9)).elidedText(volume_.driver + QStringLiteral(" · ") + volume_.mountpoint,
                                                       Qt::ElideMiddle, width() - 36));
  }

private:
  DockerVolume volume_;
};

// --------------------------------------------------------------- ContextPanel
ContextPanel::ContextPanel(QWidget *parent) : QWidget(parent)
{
  // .context: 48% width, min 400, max 860 (MainWindow sets the concrete
  // width from the window size; these bounds keep the layout sane).
  setMinimumWidth(400);
  setMaximumWidth(860);
  repaintOnThemeChange(this);

  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  // .context-head: 39px, bg-subtle, tab strip + split/close actions.
  auto *head = new QWidget(this);
  head->setFixedHeight(39);
  head->setAutoFillBackground(true);
  {
    QPalette headPalette = head->palette();
    headPalette.setColor(QPalette::Window, theme().bgSubtle);
    headPalette.setColor(QPalette::Base, theme().bgSubtle);
    head->setPalette(headPalette);
  }
  auto *headLayout = new QHBoxLayout(head);
  headLayout->setContentsMargins(4, 0, 7, 0);
  headLayout->setSpacing(6);
  auto *tabsHost = new QWidget(head);
  tabsLayout_ = new QHBoxLayout(tabsHost);
  tabsLayout_->setContentsMargins(0, 0, 0, 0);
  tabsLayout_->setSpacing(1);
  tabsLayout_->addStretch(1);
  headLayout->addWidget(tabsHost, 1);
  auto *split = new IconButton(QStringLiteral("split"), 13, head);
  split->setFixedSize(25, 25);
  split->setToolTip(QStringLiteral("Split editor"));
  connect(split, &QAbstractButton::clicked, this, &ContextPanel::toggleSplit);
  auto *close = new IconButton(QStringLiteral("close"), 13, head);
  close->setFixedSize(25, 25);
  close->setToolTip(QStringLiteral("Close panel"));
  connect(close, &QAbstractButton::clicked, this, [this] {
    closePanel();
    emit closeRequested();
  });
  headLayout->addWidget(split);
  headLayout->addWidget(close);
  outer->addWidget(head);

  auto *scroll = new ScrollArea(this);
  scroll->setBackgroundRole(false);
  auto *host = new QWidget;
  body_ = new QVBoxLayout(host);
  body_->setContentsMargins(10, 8, 10, 20);
  body_->setSpacing(2);
  body_->addStretch(1);
  scroll->setWidget(host);
  outer->addWidget(scroll, 1);

  // .context-foot: 22px, bg-subtle.
  auto *foot = new QWidget(this);
  foot->setFixedHeight(22);
  foot->setAutoFillBackground(true);
  {
    QPalette footPalette = foot->palette();
    footPalette.setColor(QPalette::Window, theme().bgSubtle);
    footPalette.setColor(QPalette::Base, theme().bgSubtle);
    foot->setPalette(footPalette);
  }
  auto *footLayout = new QHBoxLayout(foot);
  footLayout->setContentsMargins(10, 0, 10, 0);
  footerLeft_ = makeLabel(QStringLiteral("Ln 1, Col 1"), theme().textTertiary, uiFont(9.5));
  footerRight_ = makeLabel(QString(), theme().textTertiary, uiFont(9.5));
  footLayout->addWidget(footerLeft_);
  footLayout->addStretch(1);
  footLayout->addWidget(footerRight_);
  outer->addWidget(foot);

  dockerTimer_ = new QTimer(this);
  dockerTimer_->setInterval(5000);
  connect(dockerTimer_, &QTimer::timeout, this, [this] {
    if (view_ == QStringLiteral("docker") && isVisible()) refreshDocker();
  });
}

void ContextPanel::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  const Theme &t = theme();
  painter.fillRect(rect(), t.bgContainer);
  painter.setPen(QPen(t.borderTertiary, 1));
  painter.drawLine(0, 0, 0, height());
}

void ContextPanel::closePanel()
{
  hide();
  dockerTimer_->stop();
}

void ContextPanel::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  emit becameVisible();
  fadeIn(this, 240); // panel-in
}

ContextPanel::Tab *ContextPanel::findTab(const QString &key)
{
  for (Tab &tab : tabs_) {
    if (tab.key == key) return &tab;
  }
  return nullptr;
}

ContextPanel::Tab *ContextPanel::activeTab()
{
  return findTab(activeKey_);
}

const ContextPanel::Tab *ContextPanel::activeTab() const
{
  for (const Tab &tab : tabs_) {
    if (tab.key == activeKey_) return &tab;
  }
  return nullptr;
}

int ContextPanel::tabIndexOf(const QString &key) const
{
  for (int i = 0; i < tabs_.size(); ++i) {
    if (tabs_[i].key == key) return i;
  }
  return -1;
}

bool ContextPanel::hasDirtyActive() const
{
  const Tab *tab = activeTab();
  return tab && tab->kind == QStringLiteral("file") && tab->editor && tab->editor->isDirty();
}

QString ContextPanel::activeFilePath() const
{
  const Tab *tab = activeTab();
  return (tab && tab->kind == QStringLiteral("file")) ? tab->path : QString();
}

// Removes every widget from the body layout. File editors are preserved
// (reparented to the panel and hidden) so unsaved content, cursor and
// scroll survive tab switches, exactly like editor.js tab state.
void ContextPanel::detachBodyContent()
{
  dockerTimer_->stop();
  while (body_->count() > 0) {
    QLayoutItem *item = body_->takeAt(0);
    if (QWidget *widget = item->widget()) {
      bool isEditor = false;
      for (const Tab &tab : tabs_) {
        if (tab.editor == widget || tab.viewer == widget) isEditor = true;
      }
      if (isEditor) {
        widget->setParent(this);
        widget->hide();
      } else {
        widget->deleteLater();
      }
    }
    delete item;
  }
  body_->addStretch(1);
  containersLayout_ = nullptr;
  volumesLayout_ = nullptr;
  containersLabel_ = nullptr;
  volumesLabel_ = nullptr;
  emptyLabel_ = nullptr;
  logsHost_ = nullptr;
  logsTitle_ = nullptr;
  logsView_ = nullptr;
  dockerRows_.clear();
  volumeRows_.clear();
  activePane_ = nullptr;
}

void ContextPanel::clearBody()
{
  detachBodyContent();
}

CodeEditor *ContextPanel::ensureEditor(Tab &tab)
{
  if (tab.editor) return tab.editor;
  auto *editor = new CodeEditor(this);
  editor->hide();
  if (!editor->loadFile(tab.path)) {
    delete editor;
    emit toastRequested(QStringLiteral("Could not open ") + QFileInfo(tab.path).fileName(), true);
    return nullptr;
  }
  tab.editor = editor;
  connect(editor, &CodeEditor::cursorMoved, this, [this, editor](int, int) {
    if (activePane_ == editor) updateFileFooter(editor);
  });
  connect(editor, &CodeEditor::fileSaved, this, &ContextPanel::fileSaved);
  connect(editor, &CodeEditor::dirtyChanged, this, [this, editor](bool) {
    renderTabs();
    if (activePane_ == editor) updateFileFooter(editor);
  });
  auto *shortcut = new QShortcut(QKeySequence::Save, editor);
  connect(shortcut, &QShortcut::activated, this, [this, editor] {
    if (activePane_ != editor) return;
    QString error;
    if (!editor->saveFile(&error) && !error.isEmpty()) emit toastRequested(error, true);
  });
  return editor;
}

void ContextPanel::buildFileBody(Tab &tab)
{
  view_ = QStringLiteral("file");
  currentFile_ = tab.path;
  body_->setContentsMargins(0, 0, 0, 0);

  // Non-text kinds (image/pdf/media/office/binary) get a preview widget
  // instead of the code editor; text kinds that turn out to be binary on
  // sniffing fall back to the generic preview card too.
  FileKind kind = classifyFile(tab.path);
  if (kind == FileKind::Text) {
    QFile probe(tab.path);
    if (probe.open(QIODevice::ReadOnly) && probe.read(8192).contains('\0'))
      kind = FileKind::Binary;
  }
  if (kind != FileKind::Text) {
    if (!tab.viewer)
      tab.viewer = makeFilePreview(tab.path, this);
    if (tab.viewer) {
      body_->insertWidget(body_->count() - 1, tab.viewer, 20);
      tab.viewer->show();
      activePane_ = tab.viewer;
      if (footerLeft_)
        footerLeft_->setText(QFileInfo(tab.path).fileName());
      if (footerRight_) {
        footerRight_->setText(fileKindLabel(kind) + QStringLiteral(" · ")
                              + humanFileSize(QFileInfo(tab.path).size()));
      }
      return;
    }
  }

  CodeEditor *editor = ensureEditor(tab);
  if (!editor) return;
  body_->insertWidget(body_->count() - 1, editor, 20);
  editor->show();
  activePane_ = editor;
}

void ContextPanel::buildDiffBody(Tab &tab)
{
  view_ = QStringLiteral("diff");
  body_->setContentsMargins(0, 0, 0, 0);
  const QString before = tab.working ? tab.before : tab.change.before;
  const QString after = tab.working ? tab.after : tab.change.after;
  const DiffRows diff = computeDiffRows(before, after);
  tab.diffAdditions = diff.additions;
  tab.diffDeletions = diff.deletions;
  tab.diffTruncated = diff.truncated;
  const Theme &t = theme();

  // .diff-file-head (32px, bg-subtle, mono path + stats).
  auto *head = new QWidget;
  head->setFixedHeight(32);
  head->setAutoFillBackground(true);
  {
    QPalette headPalette = head->palette();
    headPalette.setColor(QPalette::Window, t.bgSubtle);
    headPalette.setColor(QPalette::Base, t.bgSubtle);
    head->setPalette(headPalette);
  }
  auto *headLayout = new QHBoxLayout(head);
  headLayout->setContentsMargins(11, 0, 11, 0);
  headLayout->setSpacing(8);
  auto *glyph = new QLabel(head);
  glyph->setPixmap(iconPixmap(QStringLiteral("diff"), 12, t.textSecondary, head->devicePixelRatioF()));
  glyph->setFixedSize(12, 12);
  headLayout->addWidget(glyph);
  auto *pathLabel = makeLabel(tab.path, t.textSecondary, codeFont(10));
  pathLabel->setWordWrap(false);
  pathLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  headLayout->addWidget(pathLabel, 1);
  headLayout->addWidget(makeLabel(QStringLiteral("+%1").arg(diff.additions), t.success, codeFont(9.5)));
  headLayout->addWidget(makeLabel(QStringLiteral("−%1").arg(diff.deletions), t.danger, codeFont(9.5)));
  body_->insertWidget(body_->count() - 1, head);

  QVector<DiffRow> changed;
  for (const DiffRow &row : diff.rows) {
    if (row.type != QLatin1Char(' ')) changed.append(row);
  }
  if (changed.isEmpty()) {
    auto *empty = makeLabel(QStringLiteral("No changes to show."), t.textTertiary, uiFont(11));
    empty->setAlignment(Qt::AlignCenter);
    body_->insertWidget(body_->count() - 1, empty, 1);
    return;
  }

  // .diff-table: old/new line numbers, sign, code; changed rows only.
  auto *table = new QTableWidget(changed.size() + (diff.truncated ? 1 : 0), 4);
  table->setFont(codeFont(11));
  table->setFrameShape(QFrame::NoFrame);
  table->setShowGrid(false);
  table->setSelectionMode(QAbstractItemView::NoSelection);
  table->setFocusPolicy(Qt::NoFocus);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->horizontalHeader()->hide();
  table->verticalHeader()->hide();
  table->verticalHeader()->setDefaultSectionSize(19);
  table->setColumnWidth(0, 42);
  table->setColumnWidth(1, 42);
  table->setColumnWidth(2, 18);
  table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
  table->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  {
    QPalette tablePalette = table->palette();
    tablePalette.setColor(QPalette::Base, t.bgContainer);
    tablePalette.setColor(QPalette::Text, t.textSecondary);
    table->setPalette(tablePalette);
  }
  const QColor addBg = t.alpha(t.success, 0.10);
  const QColor delBg = t.alpha(t.danger, 0.09);
  for (int r = 0; r < changed.size(); ++r) {
    const DiffRow &row = changed[r];
    const bool add = row.type == QLatin1Char('+');
    const int oldNo = row.oldNo;
    const int newNo = row.newNo;
    auto *oldItem = new QTableWidgetItem(oldNo > 0 ? QString::number(oldNo) : QString());
    oldItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    oldItem->setForeground(t.textMuted);
    auto *newItem = new QTableWidgetItem(newNo > 0 ? QString::number(newNo) : QString());
    newItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    newItem->setForeground(t.textMuted);
    auto *signItem = new QTableWidgetItem(add ? QStringLiteral("+") : QStringLiteral("−"));
    signItem->setTextAlignment(Qt::AlignCenter | Qt::AlignVCenter);
    signItem->setForeground(add ? t.success : t.danger);
    auto *codeItem = new QTableWidgetItem(row.text);
    codeItem->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    codeItem->setForeground(t.textSecondary);
    const QColor bg = add ? addBg : delBg;
    for (QTableWidgetItem *item : {oldItem, newItem, signItem, codeItem}) {
      item->setBackground(bg);
    }
    table->setItem(r, 0, oldItem);
    table->setItem(r, 1, newItem);
    table->setItem(r, 2, signItem);
    table->setItem(r, 3, codeItem);
    table->setRowHeight(r, 19);
  }
  if (diff.truncated) {
    const int r = changed.size();
    auto *note = new QTableWidgetItem(QStringLiteral("Diff truncated for a very large file."));
    note->setForeground(t.textTertiary);
    note->setBackground(t.bgSubtle);
    note->setFont(uiFont(10));
    table->setItem(r, 0, note);
    table->setSpan(r, 0, 1, 4);
    table->setRowHeight(r, 26);
  }
  body_->insertWidget(body_->count() - 1, table, 20);
}

void ContextPanel::buildEnvironmentBody(Tab &tab)
{
  view_ = QStringLiteral("environment");
  body_->setContentsMargins(10, 8, 10, 20);
  buildEnvironment(tab.environment);
}

void ContextPanel::buildDockerBody(Tab &tab)
{
  view_ = QStringLiteral("docker");
  workspace_ = tab.dockerWorkspace;
  body_->setContentsMargins(10, 8, 10, 20);

  containersLabel_ = addSectionTitle(QStringLiteral("Containers"));
  auto *containersHost = new QWidget;
  containersLayout_ = new QVBoxLayout(containersHost);
  containersLayout_->setContentsMargins(0, 0, 0, 0);
  containersLayout_->setSpacing(6);
  body_->insertWidget(body_->count() - 1, containersHost);

  volumesLabel_ = addSectionTitle(QStringLiteral("Volumes"));
  auto *volumesHost = new QWidget;
  volumesLayout_ = new QVBoxLayout(volumesHost);
  volumesLayout_->setContentsMargins(0, 0, 0, 0);
  volumesLayout_->setSpacing(1);
  body_->insertWidget(body_->count() - 1, volumesHost);

  emptyLabel_ = addInfoRow(QStringLiteral("Loading Docker…"), theme().textMuted, uiFont(11));

  logsHost_ = new QWidget;
  auto *logsLayout = new QVBoxLayout(logsHost_);
  logsLayout->setContentsMargins(0, 8, 0, 0);
  logsLayout->setSpacing(4);
  logsTitle_ = makeLabel(QStringLiteral("Logs"), theme().textTertiary, uiFont(9.5, QFont::DemiBold));
  logsView_ = new QPlainTextEdit(logsHost_);
  logsView_->setReadOnly(true);
  logsView_->setFont(codeFont(10));
  logsView_->setMinimumHeight(180);
  logsView_->setMaximumHeight(260);
  logsView_->setFrameShape(QFrame::NoFrame);
  QPalette palette = logsView_->palette();
  palette.setColor(QPalette::Base, theme().codeBg);
  palette.setColor(QPalette::Text, theme().textSecondary);
  logsView_->setPalette(palette);
  logsLayout->addWidget(logsTitle_);
  logsLayout->addWidget(logsView_);
  logsHost_->hide();
  body_->insertWidget(body_->count() - 1, logsHost_);

  dockerTimer_->start();
  refreshDocker();
}

void ContextPanel::updateFileFooter(CodeEditor *editor)
{
  if (!editor) return;
  const QTextCursor cursor = editor->textCursor();
  footerLeft_->setText(QStringLiteral("Ln %1, Col %2")
                           .arg(cursor.blockNumber() + 1)
                           .arg(cursor.positionInBlock() + 1));
  footerRight_->setText(QStringLiteral("%1 · %2 · %3 chars")
                            .arg(editor->languageLabel().isEmpty() ? QStringLiteral("Text") : editor->languageLabel())
                            .arg(editor->isDirty() ? QStringLiteral("Modified") : QStringLiteral("Saved"))
                            .arg(editor->content().size()));
}

void ContextPanel::updateFooterForActive()
{
  const Tab *tab = activeTab();
  if (!tab) {
    footerLeft_->setText(QStringLiteral("Ln 1, Col 1"));
    footerRight_->setText(QString());
    return;
  }
  if (tab->kind == QStringLiteral("file")) {
    if (tab->editor) updateFileFooter(tab->editor);
    return;
  }
  if (tab->kind == QStringLiteral("diff")) {
    footerLeft_->setText(QStringLiteral("+%1 −%2").arg(tab->diffAdditions).arg(tab->diffDeletions));
    footerRight_->setText(tab->diffTruncated ? QStringLiteral("Truncated") : QStringLiteral("Working change"));
    return;
  }
  footerLeft_->setText(QStringLiteral("Workspace"));
  footerRight_->setText(tab->name);
}

void ContextPanel::renderTabs()
{
  while (tabsLayout_->count() > 1) {
    QLayoutItem *item = tabsLayout_->takeAt(0);
    if (QWidget *widget = item->widget()) widget->deleteLater();
    delete item;
  }
  // The trailing stretch (last layout item) stays put.
  for (int i = 0; i < tabs_.size(); ++i) {
    const Tab &tab = tabs_[i];
    const bool dirty = tab.kind == QStringLiteral("file") && tab.editor && tab.editor->isDirty();
    auto *button = new ContextTabButton(tab.name, tab.key == activeKey_, dirty,
                                        tabsLayout_->parentWidget());
    button->setToolTip(tab.path.isEmpty() ? tab.name : tab.path);
    const QString key = tab.key;
    button->onActivate = [this, key] { activateTab(key); };
    button->onClose = [this, key] { closeTab(key); };
    tabsLayout_->insertWidget(tabsLayout_->count() - 1, button);
  }
}

void ContextPanel::activateTab(const QString &key, bool focusEditor)
{
  Tab *tab = findTab(key);
  if (!tab) return;
  activeKey_ = key;
  detachBodyContent();
  if (tab->kind == QStringLiteral("file")) buildFileBody(*tab);
  else if (tab->kind == QStringLiteral("diff")) buildDiffBody(*tab);
  else if (tab->dockerMode) buildDockerBody(*tab);
  else buildEnvironmentBody(*tab);
  renderTabs();
  updateFooterForActive();
  emit activeFileChanged(activeFilePath());
  show();
  if (focusEditor && activePane_) activePane_->setFocus();
}

void ContextPanel::pruneTabs()
{
  // Cap retained tabs (each hidden editor/viewer holds a full document
  // for the panel's lifetime): evict oldest clean file tabs first, then
  // oldest diff tabs (which hold large QTableWidgets). Active and dirty
  // tabs are never pruned.
  while (tabs_.size() >= 20) {
    QString victim;
    for (const Tab &tab : tabs_) {
      if (tab.key == activeKey_) continue;
      if (tab.kind != QStringLiteral("file")) continue;
      if (tab.editor && tab.editor->isDirty()) continue;
      victim = tab.key;
      break;
    }
    if (victim.isEmpty()) {
      for (const Tab &tab : tabs_) {
        if (tab.key == activeKey_) continue;
        if (tab.kind != QStringLiteral("diff")) continue;
        victim = tab.key;
        break;
      }
    }
    if (victim.isEmpty()) break;
    closeTab(victim);
  }
}

void ContextPanel::closeTab(const QString &key)
{
  const int index = tabIndexOf(key);
  if (index < 0) return;
  Tab tab = tabs_.at(index);
  if (tab.kind == QStringLiteral("file") && tab.editor && tab.editor->isDirty()) {
    // editor.js closeTab: confirm before discarding unsaved changes.
    auto *box = new QMessageBox(QMessageBox::Warning, QStringLiteral("Discard changes?"),
                                QStringLiteral("“%1” has unsaved changes.").arg(tab.name),
                                QMessageBox::NoButton, this);
    box->setStandardButtons(QMessageBox::Cancel);
    box->addButton(QStringLiteral("Discard"), QMessageBox::AcceptRole);
    box->setDefaultButton(QMessageBox::Cancel);
    const bool confirmed = box->exec() == QMessageBox::Accepted;
    delete box;
    if (!confirmed) return;
  }
  tabs_.remove(index);
  const bool wasActive = activeKey_ == key;
  if (tab.editor) {
    if (activePane_ == tab.editor) activePane_ = nullptr;
    // Detach from whichever layout currently holds it, then delete now:
    // a deferred delete would survive until the next event-loop turn and
    // leave a zombie editor parented inside the scroll host.
    body_->removeWidget(tab.editor);
    tab.editor->setParent(this);
    delete tab.editor;
    tab.editor = nullptr;
  }
  if (tab.viewer) {
    // Same lifecycle as the editor: detachBodyContent preserves viewers
    // hidden, so without this the (possibly WebEngine) preview widget
    // leaks for the panel's lifetime, one per closed tab.
    if (activePane_ == tab.viewer) activePane_ = nullptr;
    body_->removeWidget(tab.viewer);
    tab.viewer->setParent(this);
    delete tab.viewer;
    tab.viewer = nullptr;
  }
  if (wasActive) {
    activeKey_.clear();
    detachBodyContent();
    if (!tabs_.isEmpty()) {
      activateTab(tabs_.at(qMax(0, index - 1)).key);
      return;
    }
    renderTabs();
    updateFooterForActive();
    emit activeFileChanged(QString());
    closePanel();
    emit closeRequested();
    return;
  }
  renderTabs();
}

void ContextPanel::refreshFileTabs(const QStringList &paths)
{
  const QSet<QString> changed(paths.begin(), paths.end());
  if (changed.isEmpty()) return;
  for (Tab &tab : tabs_) {
    if (tab.kind != QStringLiteral("file") || !changed.contains(tab.path)) continue;
    if (tab.viewer) {
      // Preview tabs carry no dirty state: rebuild the viewer from disk.
      if (activePane_ == tab.viewer) {
        detachBodyContent();
        delete tab.viewer;
        tab.viewer = nullptr;
        activateTab(tab.key, false);
      } else {
        delete tab.viewer;
        tab.viewer = nullptr;
      }
      continue;
    }
    if (!tab.editor || tab.editor->isDirty()) continue;
    if (tab.editor->reloadPreservingState() && activePane_ == tab.editor) {
      updateFileFooter(tab.editor);
    }
  }
  renderTabs();
}

void ContextPanel::closeForPath(const QString &filePath)
{
  QStringList keys;
  for (const Tab &tab : tabs_) {
    if (tab.kind == QStringLiteral("file")
        && (tab.path == filePath || tab.path.startsWith(filePath + QLatin1Char('/')))) {
      keys.append(tab.key);
    }
  }
  for (const QString &key : keys) closeTab(key);
}

QLabel *ContextPanel::addSectionTitle(const QString &text)
{
  auto *label = makeLabel(text.toUpper(), theme().textTertiary, uiFont(9.5, QFont::DemiBold));
  label->setContentsMargins(4, 10, 0, 3);
  body_->insertWidget(body_->count() - 1, label);
  return label;
}

QLabel *ContextPanel::addInfoRow(const QString &text, const QColor &color, const QFont &font)
{
  auto *label = makeLabel(text, color, font);
  label->setContentsMargins(4, 1, 4, 1);
  label->setTextInteractionFlags(Qt::TextSelectableByMouse);
  body_->insertWidget(body_->count() - 1, label);
  return label;
}

void ContextPanel::showEnvironment(const EnvironmentData &data)
{
  Tab *tab = findTab(QStringLiteral("environment"));
  if (!tab) {
    pruneTabs(), tabs_.append(Tab{QStringLiteral("environment"), QStringLiteral("environment"),
                     QStringLiteral("Environment"), QString()});
    tab = &tabs_.last();
  }
  tab->name = QStringLiteral("Environment");
  tab->dockerMode = false;
  tab->environment = data;
  activateTab(tab->key, false);
}

void ContextPanel::buildEnvironment(const EnvironmentData &data)
{
  const WorkspaceService workspace(data.workspace);
  const WorkspaceInfo info = workspace.info();

  addSectionTitle(QStringLiteral("Workspace"));
  addInfoRow(data.workspace.isEmpty() ? QStringLiteral("No project open") : data.workspace,
             theme().textPrimary, uiFont(11));
  addInfoRow(info.exists ? QStringLiteral("Project root is available")
                         : QStringLiteral("Folder is not available"),
             info.exists ? theme().success : theme().danger, uiFont(10));

  addSectionTitle(QStringLiteral("Repository"));
  if (info.gitAvailable) {
    addInfoRow(QStringLiteral("Branch · %1").arg(info.branch), theme().textSecondary, uiFont(11));
    addInfoRow(QStringLiteral("%1 changed file%2").arg(info.changedFiles)
                   .arg(info.changedFiles == 1 ? QString() : QStringLiteral("s")),
               theme().textSecondary, uiFont(11));
  } else {
    addInfoRow(QStringLiteral("No git repository in this folder"), theme().textMuted, uiFont(11));
  }

  addSectionTitle(QStringLiteral("Session changes"));
  if (data.changes.isEmpty()) {
    addInfoRow(QStringLiteral("The agent has not changed files yet"), theme().textMuted, uiFont(11));
  } else {
    for (const Change &change : data.changes) {
      auto *row = new ChangeLink(change);
      connect(row, &QAbstractButton::clicked, this, [this, change] { showDiff(change); });
      body_->insertWidget(body_->count() - 1, row);
    }
  }

  addSectionTitle(QStringLiteral("Recent files"));
  if (data.recentFiles.isEmpty()) {
    addInfoRow(QStringLiteral("No files opened yet"), theme().textMuted, uiFont(11));
  } else {
    for (const QString &file : data.recentFiles) {
      addInfoRow(file, theme().textSecondary, codeFont(10));
    }
  }
}

// editor.js split(): file tab <-> its working diff tab.
void ContextPanel::toggleSplit()
{
  Tab *tab = activeTab();
  if (!tab) {
    emit toastRequested(QStringLiteral("Open a file first"), false);
    return;
  }
  if (tab->kind == QStringLiteral("file")) {
    const QString key = QStringLiteral("diff:working:") + tab->path;
    if (findTab(key)) {
      activateTab(key, false);
      return;
    }
    Tab working;
    working.key = key;
    working.kind = QStringLiteral("diff");
    working.name = QFileInfo(tab->path).fileName() + QStringLiteral(" (working)");
    working.path = tab->path;
    working.before = tab->editor ? tab->editor->originalContent() : QString();
    working.after = tab->editor ? tab->editor->content() : QString();
    working.working = true;
    pruneTabs(), tabs_.append(working);
    activateTab(key, false);
    return;
  }
  if (tab->path.isEmpty()) return;
  const QString fileKey = QStringLiteral("file:") + tab->path;
  if (findTab(fileKey)) activateTab(fileKey);
  else showFile(tab->path);
}

bool ContextPanel::eventFilter(QObject *watched, QEvent *event)
{
  Q_UNUSED(watched)
  Q_UNUSED(event)
  return QWidget::eventFilter(watched, event);
}

void ContextPanel::saveActiveFile()
{
  Tab *tab = activeTab();
  if (!tab || tab->kind != QStringLiteral("file") || !tab->editor) return;
  if (!tab->editor->isDirty()) return;
  QString error;
  if (!tab->editor->saveFile(&error) && !error.isEmpty()) emit toastRequested(error, true);
}

void ContextPanel::showFile(const QString &path)
{
  if (path.isEmpty()) return;
  const QString key = QStringLiteral("file:") + path;
  if (findTab(key)) {
    activateTab(key);
    return;
  }
  Tab tab;
  tab.key = key;
  tab.kind = QStringLiteral("file");
  tab.name = QFileInfo(path).fileName();
  tab.path = path;
  pruneTabs(), tabs_.append(tab);
  Tab *created = &tabs_.last();
  // Non-text kinds (image/pdf/media/office) open as previews via
  // buildFileBody; only text files go through the editor load check.
  // (Previously every file hit ensureEditor first, so PNG/SVG/PDF all
  // failed with "Could not open" before the preview routing could run.)
  FileKind kind = classifyFile(path);
  if (kind == FileKind::Text) {
    QFile probe(path);
    if (probe.open(QIODevice::ReadOnly) && probe.read(8192).contains('\0'))
      kind = FileKind::Binary;
  }
  if (kind == FileKind::Text && !ensureEditor(*created)) {
    tabs_.removeLast();
    renderTabs();
    return;
  }
  activateTab(key);
}

void ContextPanel::showDiff(const Change &change)
{
  const QString key = QStringLiteral("diff:") + change.id;
  if (findTab(key)) {
    activateTab(key, false);
    return;
  }
  Tab tab;
  tab.key = key;
  tab.kind = QStringLiteral("diff");
  tab.name = QFileInfo(change.path).fileName() + QStringLiteral(" (diff)");
  tab.path = change.path;
  tab.change = change;
  pruneTabs(), tabs_.append(tab);
  activateTab(key, false);
}

void ContextPanel::showDocker(const QString &workspace)
{
  Tab *tab = findTab(QStringLiteral("environment"));
  if (!tab) {
    pruneTabs(), tabs_.append(Tab{QStringLiteral("environment"), QStringLiteral("environment"),
                     QStringLiteral("Docker"), QString()});
    tab = &tabs_.last();
  }
  tab->name = QStringLiteral("Docker");
  tab->dockerMode = true;
  tab->dockerWorkspace = workspace;
  workspace_ = workspace;
  activateTab(tab->key, false);
}

void ContextPanel::refreshDocker()
{
  if (workspace_.isEmpty()) return;
  if (dockerBusy_) {
    dockerPending_ = true;
    return;
  }
  if (!dockerWatcher_) {
    dockerWatcher_ = new QFutureWatcher<DockerSnapshot>(this);
    connect(dockerWatcher_, &QFutureWatcher<DockerSnapshot>::finished, this, [this] {
      dockerBusy_ = false;
      applyDocker(dockerWatcher_->result());
      if (dockerPending_) {
        dockerPending_ = false;
        refreshDocker();
      }
    });
  }
  dockerBusy_ = true;
  const DockerService service(workspace_);
  dockerWatcher_->setFuture(QtConcurrent::run([service] { return service.list(); }));
}

void ContextPanel::applyDocker(const DockerSnapshot &snapshot)
{
  if (view_ != QStringLiteral("docker") || !containersLayout_) return;
  if (!snapshot.available) {
    if (emptyLabel_) {
      emptyLabel_->setText(QStringLiteral("Docker is not available: ") + snapshot.error);
      emptyLabel_->show();
    }
    if (containersLabel_) containersLabel_->setText(QStringLiteral("Containers"));
    return;
  }
  if (containersLabel_) containersLabel_->setText(QStringLiteral("Containers · %1").arg(snapshot.containers.size()));
  if (volumesLabel_) volumesLabel_->setText(QStringLiteral("Volumes · %1").arg(snapshot.volumes.size()));
  if (emptyLabel_) {
    emptyLabel_->setText(snapshot.containers.isEmpty()
        ? QStringLiteral("No containers belong to this project. Agents create them with normal docker commands and they appear here.")
        : QStringLiteral("Only containers and volumes that belong to this project are listed."));
    emptyLabel_->show();
  }

  QSet<QString> seen;
  for (const DockerContainer &container : snapshot.containers) {
    seen.insert(container.id);
    DockerRow *row = dockerRows_.value(container.id);
    if (!row) {
      row = new DockerRow(container);
      row->onAction = [this](const QString &id, const QString &action) { runDockerAction(id, action); };
      row->onLogs = [this](const QString &id) { loadLogs(id); };
      containersLayout_->addWidget(row);
      dockerRows_.insert(container.id, row);
    } else {
      row->setContainer(container);
    }
  }
  for (auto it = dockerRows_.begin(); it != dockerRows_.end();) {
    if (!seen.contains(it.key())) {
      it.value()->deleteLater();
      it = dockerRows_.erase(it);
    } else {
      ++it;
    }
  }

  QSet<QString> seenVolumes;
  for (const DockerVolume &volume : snapshot.volumes) {
    seenVolumes.insert(volume.name);
    if (!volumeRows_.contains(volume.name)) {
      auto *row = new VolumeRow(volume);
      volumesLayout_->addWidget(row);
      volumeRows_.insert(volume.name, row);
    }
  }
  for (auto it = volumeRows_.begin(); it != volumeRows_.end();) {
    if (!seenVolumes.contains(it.key())) {
      it.value()->deleteLater();
      it = volumeRows_.erase(it);
    } else {
      ++it;
    }
  }
}

void ContextPanel::runDockerAction(const QString &id, const QString &action)
{
  const DockerService service(workspace_);
  auto *watcher = new QFutureWatcher<QString>(this);
  connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, id, action] {
    const QString error = watcher->result();
    watcher->deleteLater();
    if (error.isEmpty()) {
      emit toastRequested(QStringLiteral("Docker: %1 · %2").arg(action, id), false);
    } else {
      emit toastRequested(error, true);
    }
    refreshDocker();
  });
  watcher->setFuture(QtConcurrent::run([service, id, action] {
    QString error;
    service.action(id, action, &error);
    return error;
  }));
}

void ContextPanel::loadLogs(const QString &id)
{
  if (!logsHost_ || !logsView_) return;
  logsHost_->show();
  logsTitle_->setText(QStringLiteral("Logs · ") + id);
  logsView_->setPlainText(QStringLiteral("Loading logs…"));
  const DockerService service(workspace_);
  auto *watcher = new QFutureWatcher<QPair<QString, QString>>(this);
  connect(watcher, &QFutureWatcher<QPair<QString, QString>>::finished, this, [this, watcher] {
    const auto result = watcher->result();
    watcher->deleteLater();
    if (!logsView_) return;
    logsView_->setPlainText(result.first.isEmpty() ? result.second : result.first);
  });
  watcher->setFuture(QtConcurrent::run([service, id] {
    QString error;
    const QString output = service.logs(id, 200, &error);
    return qMakePair(error, output);
  }));
}

} // namespace lazycoder

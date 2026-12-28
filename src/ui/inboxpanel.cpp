#include "ui/inboxpanel.h"

#include "core/theme.h"
#include "ui/glass_surfaces.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>

namespace lazycoder {
namespace {

QString relativeTime(qint64 ms)
{
  if (ms <= 0) return QString();
  const qint64 delta = QDateTime::currentMSecsSinceEpoch() - ms;
  if (delta < 60000) return QStringLiteral("just now");
  if (delta < 3600000) return QStringLiteral("%1m ago").arg(delta / 60000);
  if (delta < 86400000) return QStringLiteral("%1h ago").arg(delta / 3600000);
  return QStringLiteral("%1d ago").arg(delta / 86400000);
}

struct StatusInfo {
  QString glyph;
  QString word;
  QColor color(const Theme &t) const
  {
    if (glyph == QStringLiteral("⚠")) return t.warning;
    if (glyph == QStringLiteral("✓")) return t.success;
    if (glyph == QStringLiteral("✕")) return t.danger;
    return t.textTertiary;
  }
};

StatusInfo statusFor(const QString &status)
{
  if (status == QStringLiteral("waiting_approval")) return {QStringLiteral("⚠"), QStringLiteral("Waiting for approval")};
  if (status == QStringLiteral("done")) return {QStringLiteral("✓"), QStringLiteral("Done")};
  if (status == QStringLiteral("failed")) return {QStringLiteral("✕"), QStringLiteral("Failed")};
  if (status == QStringLiteral("cancelled")) return {QStringLiteral("■"), QStringLiteral("Cancelled")};
  if (status == QStringLiteral("paused")) return {QStringLiteral("⏸"), QStringLiteral("Paused")};
  if (status == QStringLiteral("queued")) return {QStringLiteral("•"), QStringLiteral("Queued")};
  if (status == QStringLiteral("checking")) return {QStringLiteral("…"), QStringLiteral("Checking")};
  return {QStringLiteral("•"), QStringLiteral("Running")};
}

class InboxRow : public QAbstractButton {
public:
  explicit InboxRow(const QJsonObject &task, QWidget *parent = nullptr)
      : QAbstractButton(parent), task_(task)
  {
    setFixedHeight(54);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    repaintOnThemeChange(this);
    setAccessibleName(task.value(QStringLiteral("title")).toString());
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (underMouse() || hasFocus() || isDown()) {
      if (!backdrop::surface(this, p, r, 9, backdrop::Level::Control)) {
        p.setPen(Qt::NoPen);
        p.setBrush(underMouse() ? t.bgHover : t.bgActive);
        p.drawRoundedRect(r, 9, 9);
      }
    }
    const QString status = task_.value(QStringLiteral("status")).toString();
    const StatusInfo info = statusFor(status);
    const QColor tone = info.color(t);
    p.setFont(uiFont(13, QFont::DemiBold));
    p.setPen(tone);
    p.drawText(QRectF(12, 0, 18, height()), Qt::AlignVCenter | Qt::AlignCenter, info.glyph);

    const QString project = task_.value(QStringLiteral("project")).toString();
    const QString projectName = project.section(QLatin1Char('/'), -1);
    const QString time = relativeTime(qint64(task_.value(QStringLiteral("updated_at")).toDouble()));
    QFont timeFont = uiFont(11);
    const QFontMetrics timeFm(timeFont);
    const qreal rightW = qMax(timeFm.horizontalAdvance(time), timeFm.horizontalAdvance(info.word)) + 14;
    const qreal left = 36;
    const qreal textW = qMax<qreal>(40, width() - left - rightW - 10);
    p.setFont(uiFont(13, QFont::Medium));
    p.setPen(t.textPrimary);
    const QString title = QFontMetricsF(uiFont(13, QFont::Medium))
                              .elidedText(task_.value(QStringLiteral("title")).toString(),
                                          Qt::ElideRight, textW);
    p.drawText(QRectF(left, 8, textW, 20), Qt::AlignVCenter | Qt::AlignLeft, title);
    p.setFont(uiFont(11));
    p.setPen(t.textTertiary);
    const QString sub = projectName.isEmpty() ? task_.value(QStringLiteral("origin")).toString()
                                              : projectName;
    p.drawText(QRectF(left, 27, textW, 16), Qt::AlignVCenter | Qt::AlignLeft,
               QFontMetricsF(uiFont(11)).elidedText(sub, Qt::ElideRight, textW));

    p.setFont(timeFont);
    p.setPen(t.textMuted);
    p.drawText(QRectF(width() - rightW - 2, 8, rightW, 18), Qt::AlignVCenter | Qt::AlignRight, time);
    p.setPen(info.glyph == QStringLiteral("⚠") ? t.warning : t.textSecondary);
    p.drawText(QRectF(width() - rightW - 2, 27, rightW, 18), Qt::AlignVCenter | Qt::AlignRight,
               info.word);
  }

private:
  QJsonObject task_;
};

QPushButton *chipButton(const QString &text, QWidget *parent)
{
  auto *chip = new QPushButton(text, parent);
  chip->setCheckable(true);
  chip->setCursor(Qt::PointingHandCursor);
  chip->setFixedHeight(28);
  chip->setFont(uiFont(12, QFont::Medium));
  return chip;
}

} // namespace

InboxPanel::InboxPanel(QWidget *parent) : QWidget(parent)
{
  setAttribute(Qt::WA_DeleteOnClose, false);
  setFocusPolicy(Qt::StrongFocus);
  repaintOnThemeChange(this);

  card_ = new QWidget(this);
  auto *layout = new QVBoxLayout(card_);
  layout->setContentsMargins(18, 16, 18, 14);
  layout->setSpacing(10);

  auto *head = new QHBoxLayout;
  title_ = new QLabel(QStringLiteral("Inbox"), card_);
  title_->setFont(uiFont(16, QFont::DemiBold));
  head->addWidget(title_);
  summary_ = new QLabel(card_);
  summary_->setFont(uiFont(11));
  summary_->setProperty("role", QStringLiteral("muted"));
  head->addWidget(summary_, 1);
  auto *close = new QPushButton(QStringLiteral("Close"), card_);
  close->setCursor(Qt::PointingHandCursor);
  close->setFont(uiFont(12));
  connect(close, &QPushButton::clicked, this, [this] { if (onClose) onClose(); });
  head->addWidget(close);
  layout->addLayout(head);

  auto *filters = new QHBoxLayout;
  filters->setSpacing(6);
  waitingChip_ = chipButton(QStringLiteral("Waiting"), card_);
  finishedChip_ = chipButton(QStringLiteral("Finished"), card_);
  allChip_ = chipButton(QStringLiteral("All"), card_);
  connect(waitingChip_, &QPushButton::clicked, this, [this] {
    filter_ = QStringLiteral("waiting");
    updateChips();
    if (onFilter) onFilter(filter_);
  });
  connect(finishedChip_, &QPushButton::clicked, this, [this] {
    filter_ = QStringLiteral("finished");
    updateChips();
    if (onFilter) onFilter(filter_);
  });
  connect(allChip_, &QPushButton::clicked, this, [this] {
    filter_ = QStringLiteral("inbox");
    updateChips();
    if (onFilter) onFilter(filter_);
  });
  filters->addWidget(waitingChip_);
  filters->addWidget(finishedChip_);
  filters->addWidget(allChip_);
  filters->addStretch(1);
  auto *stopAll = new QPushButton(QStringLiteral("Stop all"), card_);
  stopAll->setCursor(Qt::PointingHandCursor);
  stopAll->setFont(uiFont(12));
  connect(stopAll, &QPushButton::clicked, this, [this] { if (onStopAll) onStopAll(); });
  filters->addWidget(stopAll);
  layout->addLayout(filters);

  message_ = new QLabel(card_);
  message_->setWordWrap(true);
  message_->setFont(uiFont(12));
  message_->setProperty("role", QStringLiteral("muted"));
  message_->hide();
  layout->addWidget(message_);

  scroll_ = new QScrollArea(card_);
  scroll_->setWidgetResizable(true);
  scroll_->setFrameShape(QFrame::NoFrame);
  scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll_->viewport()->setAutoFillBackground(false);
  list_ = new QWidget(scroll_);
  list_->setAutoFillBackground(false);
  listLayout_ = new QVBoxLayout(list_);
  listLayout_->setContentsMargins(0, 0, 4, 0);
  listLayout_->setSpacing(4);
  listLayout_->addStretch(1);
  scroll_->setWidget(list_);
  layout->addWidget(scroll_, 1);

  updateChips();
  hide();
}

QRectF InboxPanel::cardRect() const
{
  const qreal w = qMin<qreal>(740, width() - 48);
  const qreal h = qMin<qreal>(600, height() - 48);
  return QRectF((width() - w) / 2.0, (height() - h) / 2.0, w, h);
}

void InboxPanel::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  if (card_) card_->setGeometry(cardRect().toRect());
}

void InboxPanel::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.fillRect(rect(), QColor(0, 0, 0, 120));
  if (!backdrop::surface(this, p, cardRect(), 14, backdrop::Level::Panel)) {
    p.setPen(QPen(theme().border, 1));
    p.setBrush(theme().bgLayout);
    p.drawRoundedRect(cardRect(), 14, 14);
  }
}

void InboxPanel::mousePressEvent(QMouseEvent *event)
{
  if (!cardRect().contains(event->position())) {
    if (onClose) onClose();
    return;
  }
  QWidget::mousePressEvent(event);
}

void InboxPanel::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_Escape) {
    if (onClose) onClose();
    return;
  }
  QWidget::keyPressEvent(event);
}

void InboxPanel::setFilter(const QString &filter)
{
  filter_ = filter;
  updateChips();
}

void InboxPanel::updateChips()
{
  if (waitingChip_) waitingChip_->setChecked(filter_ == QStringLiteral("waiting"));
  if (finishedChip_) finishedChip_->setChecked(filter_ == QStringLiteral("finished"));
  if (allChip_) allChip_->setChecked(filter_ == QStringLiteral("inbox"));
}

void InboxPanel::setMessage(const QString &message)
{
  messageText_ = message;
  if (message_) {
    message_->setText(message);
    message_->setVisible(!message.isEmpty());
  }
}

void InboxPanel::setTasks(const QJsonArray &tasks, const QString &filter)
{
  if (!filter.isEmpty() && filter != filter_) filter_ = filter;
  tasks_ = tasks;
  updateChips();
  rebuild();
}

void InboxPanel::rebuild()
{
  if (!listLayout_) return;
  while (listLayout_->count() > 1) {
    QLayoutItem *item = listLayout_->takeAt(0);
    if (item->widget()) item->widget()->deleteLater();
    delete item;
  }
  int waiting = 0;
  for (const QJsonValue &value : tasks_) {
    const QJsonObject task = value.toObject();
    if (task.value(QStringLiteral("status")).toString() == QStringLiteral("waiting_approval")) ++waiting;
    auto *row = new InboxRow(task, list_);
    connect(row, &QAbstractButton::clicked, this, [this, task] {
      if (onOpenTask) onOpenTask(task);
    });
    listLayout_->insertWidget(listLayout_->count() - 1, row);
  }
  if (summary_) {
    summary_->setText(tasks_.isEmpty()
                          ? QStringLiteral("Nothing here yet")
                          : QStringLiteral("%1 item(s)%2").arg(tasks_.size()).arg(
                                waiting > 0 ? QStringLiteral(" · %1 waiting").arg(waiting) : QString()));
  }
  if (message_ && !messageText_.isEmpty()) message_->show();
  else if (message_ && tasks_.isEmpty())
    setMessage(QStringLiteral("Tasks you start in the background, approvals waiting for you and "
                              "finished runs appear here."));
  else if (message_ && !tasks_.isEmpty() && messageText_.startsWith(QStringLiteral("Tasks you start")))
    setMessage(QString());
}

} // namespace lazycoder

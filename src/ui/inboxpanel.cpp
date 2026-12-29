#include "ui/inboxpanel.h"

#include "core/theme.h"
#include "ui/glass_surfaces.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QAbstractButton>
#include <QDateTime>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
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
  QString icon;
  QString word;
  ChipTone tone = ChipTone::Muted;
};

StatusInfo statusFor(const QString &status)
{
  if (status == QStringLiteral("waiting_approval"))
    return {QStringLiteral("alert"), QStringLiteral("Waiting for approval"), ChipTone::Warning};
  if (status == QStringLiteral("done"))
    return {QStringLiteral("check"), QStringLiteral("Done"), ChipTone::Success};
  if (status == QStringLiteral("failed"))
    return {QStringLiteral("close"), QStringLiteral("Failed"), ChipTone::Danger};
  if (status == QStringLiteral("cancelled"))
    return {QStringLiteral("stop"), QStringLiteral("Cancelled"), ChipTone::Muted};
  if (status == QStringLiteral("paused"))
    return {QStringLiteral("pause"), QStringLiteral("Paused"), ChipTone::Warning};
  if (status == QStringLiteral("queued"))
    return {QStringLiteral("history"), QStringLiteral("Queued"), ChipTone::Muted};
  if (status == QStringLiteral("checking"))
    return {QStringLiteral("refresh"), QStringLiteral("Checking"), ChipTone::Info};
  return {QStringLiteral("play"), QStringLiteral("Running"), ChipTone::Info};
}

QColor toneColor(ChipTone tone, const Theme &t)
{
  switch (tone) {
    case ChipTone::Primary: return t.accent;
    case ChipTone::Success: return t.success;
    case ChipTone::Warning: return t.warning;
    case ChipTone::Danger: return t.danger;
    case ChipTone::Info: return t.info;
    case ChipTone::Muted: return t.textTertiary;
  }
  return t.textTertiary;
}

class InboxGlyphTile : public QWidget {
public:
  InboxGlyphTile(const QString &icon, int size, QWidget *parent = nullptr)
      : QWidget(parent), icon_(icon)
  {
    setFixedSize(size, size);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    repaintOnThemeChange(this);
  }

  void setState(const QString &icon, bool alert)
  {
    icon_ = icon;
    alert_ = alert;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QColor tone = alert_ ? t.warning : t.violet;
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor bg = tone;
    bg.setAlphaF(t.dark ? 0.15 : 0.11);
    QColor border = tone;
    border.setAlphaF(t.dark ? 0.30 : 0.24);
    p.setPen(QPen(border, 1));
    p.setBrush(bg);
    const qreal radius = width() * 0.28;
    p.drawRoundedRect(r, radius, radius);
    const qreal iconSize = width() * 0.5;
    paintIcon(p, icon_, QRectF((width() - iconSize) / 2.0, (height() - iconSize) / 2.0,
                               iconSize, iconSize),
              tone, 1.8);
  }

private:
  QString icon_;
  bool alert_ = false;
};

class InboxTabButton : public QAbstractButton {
public:
  explicit InboxTabButton(const QString &text, QWidget *parent = nullptr)
      : QAbstractButton(parent)
  {
    setText(text);
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setFixedHeight(28);
    setFont(uiFont(12, QFont::Medium));
    setAccessibleName(text);
    repaintOnThemeChange(this);
  }

  QSize sizeHint() const override
  {
    const int textW = QFontMetricsF(font()).horizontalAdvance(text());
    return QSize(qMax(76, int(textW) + 26), 28);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const bool on = isChecked();
    if (on) {
      p.setPen(QPen(t.alpha(t.violet, 0.38), 1));
      p.setBrush(t.violetSoft);
    } else {
      p.setPen(Qt::NoPen);
      p.setBrush(underMouse() ? t.bgHover : QBrush(Qt::transparent));
    }
    p.drawRoundedRect(r, 7, 7);
    p.setFont(font());
    p.setPen(on ? t.violet : t.textSecondary);
    p.drawText(rect(), Qt::AlignCenter, text());
    if (keyboardFocus_ && hasFocus()) paintHIGFocusRing(p, r, 7);
  }

  void enterEvent(QEnterEvent *event) override
  {
    QAbstractButton::enterEvent(event);
    update();
  }
  void leaveEvent(QEvent *event) override
  {
    QAbstractButton::leaveEvent(event);
    update();
  }
  void focusInEvent(QFocusEvent *event) override
  {
    QAbstractButton::focusInEvent(event);
    keyboardFocus_ = isKeyboardFocusReason(event->reason());
    update();
  }
  void focusOutEvent(QFocusEvent *event) override
  {
    QAbstractButton::focusOutEvent(event);
    keyboardFocus_ = false;
    update();
  }

private:
  bool keyboardFocus_ = false;
};

class InboxFilterBar : public QWidget {
public:
  explicit InboxFilterBar(QWidget *parent = nullptr) : QWidget(parent)
  {
    setAttribute(Qt::WA_TranslucentBackground);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, p, r, 10, backdrop::Level::Control)) {
      p.setPen(QPen(t.borderTertiary, 1));
      p.setBrush(t.bgSubtle);
      p.drawRoundedRect(r, 10, 10);
    }
  }
};

class InboxActionButton : public QAbstractButton {
public:
  InboxActionButton(const QString &icon, const QString &text, bool destructive,
                    QWidget *parent = nullptr)
      : QAbstractButton(parent), icon_(icon), text_(text), destructive_(destructive)
  {
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setFixedHeight(32);
    setAccessibleName(text);
    repaintOnThemeChange(this);
  }

  QSize sizeHint() const override
  {
    const int textW = QFontMetricsF(uiFont(12, QFont::Medium)).horizontalAdvance(text_);
    return QSize(int(textW) + 46, 32);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const QColor tone = destructive_ ? t.danger : t.textSecondary;
    if (!isEnabled()) p.setOpacity(0.4);
    QColor fill = destructive_ && underMouse() ? t.dangerSoft : (underMouse() ? t.bgHover : Qt::transparent);
    p.setPen(QPen(underMouse() && destructive_ ? t.alpha(t.danger, 0.35) : t.borderTertiary, 1));
    p.setBrush(fill);
    p.drawRoundedRect(r, 8, 8);
    const qreal iconSize = 13;
    const qreal iconX = 10;
    paintIcon(p, icon_, QRectF(iconX, (height() - iconSize) / 2.0, iconSize, iconSize),
              tone, 1.7);
    p.setFont(uiFont(12, QFont::Medium));
    p.setPen(tone);
    p.drawText(QRectF(iconX + iconSize + 6, 0, width() - iconX - iconSize - 14, height()),
               Qt::AlignVCenter | Qt::AlignLeft, text_);
    if (keyboardFocus_ && hasFocus()) paintHIGFocusRing(p, r, 8);
  }

  void enterEvent(QEnterEvent *event) override
  {
    QAbstractButton::enterEvent(event);
    update();
  }
  void leaveEvent(QEvent *event) override
  {
    QAbstractButton::leaveEvent(event);
    update();
  }
  void focusInEvent(QFocusEvent *event) override
  {
    QAbstractButton::focusInEvent(event);
    keyboardFocus_ = isKeyboardFocusReason(event->reason());
    update();
  }
  void focusOutEvent(QFocusEvent *event) override
  {
    QAbstractButton::focusOutEvent(event);
    keyboardFocus_ = false;
    update();
  }

private:
  QString icon_;
  QString text_;
  bool destructive_ = false;
  bool keyboardFocus_ = false;
};

class InboxRow : public QAbstractButton {
public:
  explicit InboxRow(const QJsonObject &task, QWidget *parent = nullptr)
      : QAbstractButton(parent), task_(task)
  {
    setFixedHeight(60);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    repaintOnThemeChange(this);
    const QString status = task.value(QStringLiteral("status")).toString();
    setAccessibleName(task.value(QStringLiteral("title")).toString());
    setAccessibleDescription(statusFor(status).word);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (underMouse() || hasFocus() || isDown()) {
      if (!backdrop::surface(this, p, r, 10, backdrop::Level::Control)) {
        p.setPen(QPen(t.borderTertiary, 1));
        p.setBrush(isDown() ? t.bgActive : t.bgHover);
        p.drawRoundedRect(r, 10, 10);
      }
    }
    const QString status = task_.value(QStringLiteral("status")).toString();
    const StatusInfo info = statusFor(status);
    const QColor tone = toneColor(info.tone, t);

    const QRectF tile(10, (height() - 30) / 2.0, 30, 30);
    QColor tileBg = tone;
    tileBg.setAlphaF(t.dark ? 0.14 : 0.11);
    QColor tileBorder = tone;
    tileBorder.setAlphaF(t.dark ? 0.28 : 0.22);
    p.setPen(QPen(tileBorder, 1));
    p.setBrush(tileBg);
    p.drawRoundedRect(tile, 9, 9);
    paintIcon(p, info.icon, QRectF(tile.x() + 8, tile.y() + 8, 14, 14), tone, 1.8);

    const QString project = task_.value(QStringLiteral("project")).toString();
    const QString projectName = project.section(QLatin1Char('/'), -1);
    const QString time = relativeTime(qint64(task_.value(QStringLiteral("updated_at")).toDouble()));
    const QFont chipFont = uiFont(10.5, QFont::DemiBold);
    const qreal chipW = qMax<qreal>(66, QFontMetricsF(chipFont).horizontalAdvance(info.word) + 18);
    const qreal chipH = 22;
    const QRectF chip(width() - 12 - chipW, 9, chipW, chipH);
    QColor chipBg = tone;
    chipBg.setAlphaF(t.dark ? 0.14 : 0.11);
    p.setPen(Qt::NoPen);
    p.setBrush(chipBg);
    p.drawRoundedRect(chip, 6, 6);
    p.setFont(chipFont);
    p.setPen(tone);
    p.drawText(chip, Qt::AlignCenter, info.word);

    p.setFont(uiFont(11));
    p.setPen(t.textMuted);
    p.drawText(QRectF(width() - 132, 34, 120, 16), Qt::AlignVCenter | Qt::AlignRight, time);

    const qreal left = 50;
    const qreal textW = qMax<qreal>(60, width() - left - qMax<qreal>(chipW, 120) - 22);
    p.setFont(uiFont(13, QFont::Medium));
    p.setPen(t.textPrimary);
    const QString title = QFontMetricsF(uiFont(13, QFont::Medium))
                              .elidedText(task_.value(QStringLiteral("title")).toString(),
                                          Qt::ElideRight, textW);
    p.drawText(QRectF(left, 9, textW, 21), Qt::AlignVCenter | Qt::AlignLeft, title);
    p.setFont(uiFont(11.5));
    p.setPen(t.textTertiary);
    const QString sub = projectName.isEmpty() ? task_.value(QStringLiteral("origin")).toString()
                                              : projectName;
    p.drawText(QRectF(left, 31, textW, 18), Qt::AlignVCenter | Qt::AlignLeft,
               QFontMetricsF(uiFont(11.5)).elidedText(sub, Qt::ElideRight, textW));

    if (keyboardFocus_ && hasFocus()) paintHIGFocusRing(p, r, 10);
  }

  void enterEvent(QEnterEvent *event) override
  {
    QAbstractButton::enterEvent(event);
    update();
  }
  void leaveEvent(QEvent *event) override
  {
    QAbstractButton::leaveEvent(event);
    update();
  }
  void focusInEvent(QFocusEvent *event) override
  {
    QAbstractButton::focusInEvent(event);
    keyboardFocus_ = isKeyboardFocusReason(event->reason());
    update();
  }
  void focusOutEvent(QFocusEvent *event) override
  {
    QAbstractButton::focusOutEvent(event);
    keyboardFocus_ = false;
    update();
  }

private:
  QJsonObject task_;
  bool keyboardFocus_ = false;
};

class InboxDivider : public QWidget {
public:
  explicit InboxDivider(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(1);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.fillRect(rect(), theme().borderTertiary);
  }
};

QString defaultEmptyMessage()
{
  return QStringLiteral("Tasks you start in the background, approvals waiting for you and "
                        "finished runs appear here.");
}

} // namespace

InboxPanel::InboxPanel(QWidget *parent) : QWidget(parent)
{
  setAttribute(Qt::WA_DeleteOnClose, false);
  setFocusPolicy(Qt::StrongFocus);
  repaintOnThemeChange(this);

  card_ = new QWidget(this);
  auto *layout = new QVBoxLayout(card_);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  auto *head = new QWidget(card_);
  auto *headLayout = new QHBoxLayout(head);
  headLayout->setContentsMargins(20, 16, 16, 14);
  headLayout->setSpacing(12);
  auto *headerTile = new InboxGlyphTile(QStringLiteral("inbox"), 38, head);
  headLayout->addWidget(headerTile, 0, Qt::AlignVCenter);
  auto *headCopy = new QWidget(head);
  auto *headCopyLayout = new QVBoxLayout(headCopy);
  headCopyLayout->setContentsMargins(0, 0, 0, 0);
  headCopyLayout->setSpacing(2);
  title_ = new QLabel(QStringLiteral("Inbox"), headCopy);
  title_->setFont(uiFont(16, QFont::DemiBold));
  QPalette titlePalette;
  titlePalette.setColor(QPalette::WindowText, theme().textPrimary);
  title_->setPalette(titlePalette);
  headCopyLayout->addWidget(title_);
  summary_ = new QLabel(headCopy);
  summary_->setFont(uiFont(11.5));
  QPalette summaryPalette;
  summaryPalette.setColor(QPalette::WindowText, theme().textTertiary);
  summary_->setPalette(summaryPalette);
  headCopyLayout->addWidget(summary_);
  headLayout->addWidget(headCopy, 1);
  auto *close = new IconButton(QStringLiteral("close"), 14, head);
  close->setObjectName(QStringLiteral("inboxCloseButton"));
  close->setFixedSize(30, 30);
  close->setRadius(8);
  close->setToolTip(QStringLiteral("Close (Esc)"));
  close->setAccessibleName(QStringLiteral("Close inbox"));
  connect(close, &QAbstractButton::clicked, this, [this] { if (onClose) onClose(); });
  headLayout->addWidget(close, 0, Qt::AlignTop);
  layout->addWidget(head);
  layout->addWidget(new InboxDivider(card_));

  auto *body = new QWidget(card_);
  auto *bodyLayout = new QVBoxLayout(body);
  bodyLayout->setContentsMargins(20, 14, 20, 16);
  bodyLayout->setSpacing(12);

  auto *filters = new QHBoxLayout;
  filters->setSpacing(8);
  auto *filterBar = new InboxFilterBar(body);
  auto *filterLayout = new QHBoxLayout(filterBar);
  filterLayout->setContentsMargins(3, 3, 3, 3);
  filterLayout->setSpacing(2);
  waitingChip_ = new InboxTabButton(QStringLiteral("Waiting"), filterBar);
  finishedChip_ = new InboxTabButton(QStringLiteral("Finished"), filterBar);
  allChip_ = new InboxTabButton(QStringLiteral("All"), filterBar);
  filterLayout->addWidget(waitingChip_);
  filterLayout->addWidget(finishedChip_);
  filterLayout->addWidget(allChip_);
  filterBar->setFixedHeight(34);
  filters->addWidget(filterBar);
  filters->addStretch(1);
  auto *stopAll = new InboxActionButton(QStringLiteral("stop"), QStringLiteral("Stop all"), true, body);
  stopAll->setToolTip(QStringLiteral("Stop every running background task"));
  connect(stopAll, &QAbstractButton::clicked, this, [this] { if (onStopAll) onStopAll(); });
  filters->addWidget(stopAll, 0, Qt::AlignVCenter);
  connect(waitingChip_, &QAbstractButton::clicked, this, [this] {
    filter_ = QStringLiteral("waiting");
    updateChips();
    if (onFilter) onFilter(filter_);
  });
  connect(finishedChip_, &QAbstractButton::clicked, this, [this] {
    filter_ = QStringLiteral("finished");
    updateChips();
    if (onFilter) onFilter(filter_);
  });
  connect(allChip_, &QAbstractButton::clicked, this, [this] {
    filter_ = QStringLiteral("inbox");
    updateChips();
    if (onFilter) onFilter(filter_);
  });
  bodyLayout->addLayout(filters);

  scroll_ = new QScrollArea(body);
  scroll_->setWidgetResizable(true);
  scroll_->setFrameShape(QFrame::NoFrame);
  scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll_->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical, scroll_));
  scroll_->viewport()->setAutoFillBackground(false);
  scroll_->setStyleSheet(QStringLiteral("QScrollArea{background:transparent;border:0;}"));
  list_ = new QWidget(scroll_);
  list_->setAutoFillBackground(false);
  listLayout_ = new QVBoxLayout(list_);
  listLayout_->setContentsMargins(0, 0, 6, 0);
  listLayout_->setSpacing(4);
  listLayout_->addStretch(1);
  scroll_->setWidget(list_);
  bodyLayout->addWidget(scroll_, 1);

  emptyState_ = new QWidget(body);
  auto *emptyLayout = new QVBoxLayout(emptyState_);
  emptyLayout->setContentsMargins(0, 0, 0, 0);
  emptyLayout->setSpacing(10);
  emptyLayout->addStretch(1);
  emptyTile_ = new InboxGlyphTile(QStringLiteral("inbox"), 56, emptyState_);
  emptyLayout->addWidget(emptyTile_, 0, Qt::AlignHCenter);
  emptyTitle_ = new QLabel(QStringLiteral("You're all caught up"), emptyState_);
  emptyTitle_->setAlignment(Qt::AlignCenter);
  emptyTitle_->setFont(uiFont(15, QFont::DemiBold));
  QPalette emptyTitlePalette;
  emptyTitlePalette.setColor(QPalette::WindowText, theme().textPrimary);
  emptyTitle_->setPalette(emptyTitlePalette);
  emptyLayout->addWidget(emptyTitle_);
  emptyText_ = new QLabel(emptyState_);
  emptyText_->setAlignment(Qt::AlignCenter);
  emptyText_->setWordWrap(true);
  emptyText_->setFixedWidth(420);
  emptyText_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Minimum);
  emptyText_->setFont(uiFont(12));
  QPalette emptyTextPalette;
  emptyTextPalette.setColor(QPalette::WindowText, theme().textTertiary);
  emptyText_->setPalette(emptyTextPalette);
  emptyLayout->addWidget(emptyText_, 0, Qt::AlignHCenter);
  emptyLayout->addStretch(1);
  emptyState_->hide();
  bodyLayout->addWidget(emptyState_, 1);

  layout->addWidget(body, 1);

  const auto refreshLabelPalettes = [this] {
    const Theme &current = theme();
    QPalette titlePalette;
    titlePalette.setColor(QPalette::WindowText, current.textPrimary);
    title_->setPalette(titlePalette);
    QPalette summaryPalette;
    summaryPalette.setColor(QPalette::WindowText, current.textTertiary);
    summary_->setPalette(summaryPalette);
    QPalette emptyTitlePalette;
    emptyTitlePalette.setColor(QPalette::WindowText, current.textPrimary);
    emptyTitle_->setPalette(emptyTitlePalette);
    QPalette emptyTextPalette;
    emptyTextPalette.setColor(QPalette::WindowText, current.textTertiary);
    emptyText_->setPalette(emptyTextPalette);
  };
  refreshLabelPalettes();
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, refreshLabelPalettes);

  updateChips();
  updateSummary();
  updateEmptyState();
  hide();
}

QRectF InboxPanel::cardRect() const
{
  const qreal w = qMin<qreal>(760, width() - 48);
  const qreal h = qMin<qreal>(620, height() - 48);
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
  if (!backdrop::surface(this, p, cardRect(), 16, backdrop::Level::Panel)) {
    p.setPen(QPen(theme().border, 1));
    p.setBrush(theme().bgLayout);
    p.drawRoundedRect(cardRect(), 16, 16);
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
  updateSummary();
  updateEmptyState();
}

void InboxPanel::updateSummary()
{
  if (!summary_) return;
  if (tasks_.isEmpty()) {
    const bool offline = messageText_.contains(QStringLiteral("offline"), Qt::CaseInsensitive);
    summary_->setText(offline ? QStringLiteral("Background service offline")
                              : QStringLiteral("Nothing here yet"));
    return;
  }
  int waiting = 0;
  for (const QJsonValue &value : tasks_) {
    if (value.toObject().value(QStringLiteral("status")).toString()
        == QStringLiteral("waiting_approval"))
      ++waiting;
  }
  const QString itemWord = tasks_.size() == 1 ? QStringLiteral("item") : QStringLiteral("items");
  summary_->setText(QStringLiteral("%1 %2%3").arg(tasks_.size()).arg(itemWord).arg(
      waiting > 0 ? QStringLiteral(" · %1 waiting").arg(waiting) : QString()));
}

void InboxPanel::updateEmptyState()
{
  if (!scroll_ || !emptyState_) return;
  const bool empty = tasks_.isEmpty();
  scroll_->setVisible(!empty);
  emptyState_->setVisible(empty);
  if (!empty) return;
  const bool offline = messageText_.contains(QStringLiteral("offline"), Qt::CaseInsensitive);
  if (emptyTile_) {
    static_cast<InboxGlyphTile *>(emptyTile_)
        ->setState(offline ? QStringLiteral("alert") : QStringLiteral("inbox"), offline);
  }
  if (emptyTitle_) {
    emptyTitle_->setText(offline ? QStringLiteral("Inbox unavailable")
                                 : QStringLiteral("You're all caught up"));
  }
  if (emptyText_) {
    const QString text = messageText_.isEmpty() ? defaultEmptyMessage() : messageText_;
    emptyText_->setText(text);
    const QRect bounds = QFontMetrics(uiFont(12))
                             .boundingRect(QRect(0, 0, 420, 1000), Qt::TextWordWrap, text);
    emptyText_->setFixedHeight(bounds.height() + 4);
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
  for (const QJsonValue &value : tasks_) {
    const QJsonObject task = value.toObject();
    auto *row = new InboxRow(task, list_);
    connect(row, &QAbstractButton::clicked, this, [this, task] {
      if (onOpenTask) onOpenTask(task);
    });
    listLayout_->insertWidget(listLayout_->count() - 1, row);
  }
  if (tasks_.isEmpty() && messageText_.isEmpty())
    messageText_ = defaultEmptyMessage();
  else if (!tasks_.isEmpty() && messageText_.startsWith(QStringLiteral("Tasks you start")))
    messageText_.clear();
  updateSummary();
  updateEmptyState();
}

} // namespace lazycoder

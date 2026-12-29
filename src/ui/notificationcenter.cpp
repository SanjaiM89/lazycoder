#include "ui/notificationcenter.h"

#include "core/theme.h"
#include "ui/glass_surfaces.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>

namespace lazycoder {
namespace {

const Theme &currentTheme() { return ThemeManager::instance().theme(); }

QStringList wrapNotificationText(const QString &text, const QFont &font, int maxWidth)
{
  const QFontMetrics metrics(font);
  QStringList lines;
  for (const QString &paragraph : text.split(QLatin1Char('\n'))) {
    if (paragraph.isEmpty()) {
      lines.append(QString());
      continue;
    }
    QString current;
    const auto flush = [&] {
      lines.append(current);
      current.clear();
    };
    for (const QString &rawWord : paragraph.split(QLatin1Char(' '), Qt::KeepEmptyParts)) {
      QString word = rawWord;
      while (metrics.horizontalAdvance(word) > maxWidth && !word.isEmpty()) {
        if (!current.isEmpty()) {
          flush();
          continue;
        }
        int cut = 1;
        while (cut < word.size() && metrics.horizontalAdvance(word.left(cut + 1)) <= maxWidth) ++cut;
        lines.append(word.left(cut));
        word = word.mid(cut);
      }
      if (current.isEmpty()) current = word;
      else if (metrics.horizontalAdvance(current + QLatin1Char(' ') + word) <= maxWidth)
        current += QLatin1Char(' ') + word;
      else {
        flush();
        current = word;
      }
    }
    if (!current.isEmpty()) lines.append(current);
  }
  if (lines.isEmpty()) lines.append(QString());
  return lines;
}

QColor toneFor(NotificationKind kind, const Theme &t)
{
  switch (kind) {
  case NotificationKind::Success: return t.success;
  case NotificationKind::Warning: return t.warning;
  case NotificationKind::Error: return t.danger;
  case NotificationKind::Bot: return t.violet;
  case NotificationKind::Info: break;
  }
  return t.info;
}

QString glyphFor(NotificationKind kind)
{
  switch (kind) {
  case NotificationKind::Success: return QStringLiteral("check");
  case NotificationKind::Warning:
  case NotificationKind::Error: return QStringLiteral("alert");
  case NotificationKind::Bot: return QStringLiteral("sparkles");
  case NotificationKind::Info: break;
  }
  return QStringLiteral("info");
}

QString rgba(const QColor &color, int alpha)
{
  return QStringLiteral("rgba(%1,%2,%3,%4)")
      .arg(color.red()).arg(color.green()).arg(color.blue()).arg(alpha);
}

} // namespace

NotificationKind notificationKindFromString(const QString &kind)
{
  const QString k = kind.trimmed().toLower();
  if (k == QStringLiteral("success")) return NotificationKind::Success;
  if (k == QStringLiteral("warning")) return NotificationKind::Warning;
  if (k == QStringLiteral("error") || k == QStringLiteral("danger")) return NotificationKind::Error;
  if (k == QStringLiteral("bot") || k == QStringLiteral("team")) return NotificationKind::Bot;
  return NotificationKind::Info;
}

QString notificationKindName(NotificationKind kind)
{
  switch (kind) {
  case NotificationKind::Success: return QStringLiteral("success");
  case NotificationKind::Warning: return QStringLiteral("warning");
  case NotificationKind::Error: return QStringLiteral("error");
  case NotificationKind::Bot: return QStringLiteral("bot");
  case NotificationKind::Info: break;
  }
  return QStringLiteral("info");
}

// ------------------------------------------------------------------- Card
class NotificationCenter::Card : public QWidget {
public:
  Card(const QString &id, const QString &title, const QString &message, NotificationKind kind,
       const QString &actionText, const QString &actionId, int timeoutMs, QWidget *parent)
      : QWidget(parent), id_(id), title_(title), message_(message), actionText_(actionText),
        actionId_(actionId), kind_(kind), timeoutMs_(timeoutMs), remainingMs_(timeoutMs)
  {
    setObjectName(QStringLiteral("notificationCard"));
    setProperty("cardId", id);
    setProperty("title", title);
    setProperty("message", message);
    setProperty("kind", notificationKindName(kind));
    setProperty("actionId", actionId);
    setAttribute(Qt::WA_Hover);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

    effect_ = new QGraphicsOpacityEffect(this);
    effect_->setOpacity(0.0);
    setGraphicsEffect(effect_);

    if (!actionText_.isEmpty()) {
      actionButton_ = new QPushButton(actionText_, this);
      actionButton_->setObjectName(QStringLiteral("notificationAction"));
      actionButton_->setCursor(Qt::PointingHandCursor);
      actionButton_->setFocusPolicy(Qt::NoFocus);
      actionButton_->setProperty("actionId", actionId_);
      applyButtonStyle();
      connect(actionButton_, &QPushButton::clicked, this, [this] {
        if (onAction) onAction();
      });
    }
    closeButton_ = new IconButton(QStringLiteral("close"), 11, this);
    closeButton_->setObjectName(QStringLiteral("notificationClose"));
    closeButton_->setFixedSize(24, 24);
    closeButton_->setRadius(5);
    closeButton_->setTone(Tone::Muted);
    closeButton_->setToolTip(QStringLiteral("Dismiss"));
    connect(closeButton_, &QAbstractButton::clicked, this, [this] {
      if (onClose) onClose();
    });

    if (timeoutMs_ > 0) {
      timer_ = new QTimer(this);
      timer_->setInterval(50);
      connect(timer_, &QTimer::timeout, this, [this] {
        remainingMs_ -= 50;
        if (remainingMs_ <= 0) {
          remainingMs_ = 0;
          if (timer_) timer_->stop();
          if (onExpired) onExpired();
          return;
        }
        update();
      });
      timer_->start();
    }
  }

  QString id() const { return id_; }
  QString title() const { return title_; }
  QString message() const { return message_; }
  QString actionId() const { return actionId_; }

  void applyButtonStyle()
  {
    if (!actionButton_) return;
    const Theme &t = currentTheme();
    const QColor tone = toneFor(kind_, t);
    actionButton_->setStyleSheet(
        QStringLiteral("QPushButton{background:%1;color:%2;border:1px solid %3;border-radius:7px;"
                       "padding:0 11px;font-size:11px;font-weight:600;text-align:left;}"
                       "QPushButton:hover{background:%4;}")
            .arg(rgba(tone, 34), tone.name(), rgba(tone, 92), rgba(tone, 64)));
  }

  void setAvailableWidth(int availableWidth)
  {
    const int width = qBound(200, qMin(400, availableWidth), 400);
    recomputeLayout(width);
    setFixedSize(width, height_);
    updateButtons();
    update();
  }

  void showAnimated()
  {
    show();
    if (!uiAnimationsEnabled()) {
      effect_->setOpacity(1.0);
      slideOffset_ = 0.0;
      return;
    }
    auto *fade = new QPropertyAnimation(effect_, "opacity", this);
    fade->setDuration(180);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);
    fade->start(QAbstractAnimation::DeleteWhenStopped);
    slideOffset_ = 22.0;
    auto *slide = new QVariantAnimation(this);
    slide->setDuration(210);
    slide->setStartValue(22.0);
    slide->setEndValue(0.0);
    slide->setEasingCurve(QEasingCurve::OutCubic);
    connect(slide, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
      slideOffset_ = value.toReal();
      update();
    });
    slide->start(QAbstractAnimation::DeleteWhenStopped);
  }

  void fadeOut(std::function<void()> done)
  {
    if (fading_) return;
    fading_ = true;
    if (timer_) timer_->stop();
    if (!uiAnimationsEnabled() || !effect_) {
      if (done) done();
      return;
    }
    auto *fade = new QPropertyAnimation(effect_, "opacity", this);
    fade->setDuration(150);
    fade->setStartValue(effect_->opacity());
    fade->setEndValue(0.0);
    fade->setEasingCurve(QEasingCurve::InCubic);
    connect(fade, &QPropertyAnimation::finished, this, [done] {
      if (done) done();
    });
    fade->start(QAbstractAnimation::DeleteWhenStopped);
  }

  std::function<void()> onClose;
  std::function<void()> onAction;
  std::function<void()> onActivate;
  std::function<void()> onExpired;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.translate(slideOffset_, 0);
    const Theme &t = currentTheme();
    const QColor tone = toneFor(kind_, t);

    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, t.dark ? 46 : 18));
    p.drawRoundedRect(bounds.translated(0, 4), 12, 12);

    const bool glass = backdrop::surface(this, p, bounds, 12, backdrop::Level::Popup);
    if (!glass) {
      QLinearGradient gradient(bounds.topLeft(), bounds.bottomRight());
      gradient.setColorAt(0.0, t.bgElevated.lighter(t.dark ? 112 : 100));
      gradient.setColorAt(1.0, t.bgElevated);
      p.setBrush(gradient);
      p.setPen(QPen(t.border, 1.0));
      p.drawRoundedRect(bounds, 12, 12);
    }

    p.save();
    QPainterPath clip;
    clip.addRoundedRect(bounds, 12, 12);
    p.setClipPath(clip);
    p.setPen(Qt::NoPen);
    p.setBrush(tone);
    p.drawRect(QRectF(0, 0, 3, height()));
    if (timeoutMs_ > 0 && remainingMs_ >= 0) {
      const qreal fraction = qBound<qreal>(0.0, qreal(remainingMs_) / qreal(timeoutMs_), 1.0);
      p.setBrush(QColor(tone.red(), tone.green(), tone.blue(), 130));
      p.drawRect(QRectF(0, height() - 3, width() * fraction, 3));
    }
    p.restore();

    const QPointF discCenter(31, 29);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(tone.red(), tone.green(), tone.blue(), 38));
    p.drawEllipse(discCenter, 15, 15);
    paintIcon(p, glyphFor(kind_), QRectF(discCenter.x() - 7.5, discCenter.y() - 7.5, 15, 15), tone, 1.8);

    const int textX = 58;
    const int textWidth = width() - textX - 16;
    int y = 14;
    if (!title_.isEmpty()) {
      p.setFont(uiFont(12.5, QFont::DemiBold));
      p.setPen(t.textPrimary);
      const QFontMetrics tf(p.font());
      p.drawText(QRect(textX, y, qMax(40, textWidth - 30), tf.height()), Qt::AlignLeft | Qt::AlignVCenter,
                 tf.elidedText(title_, Qt::ElideRight, qMax(40, textWidth - 30)));
      y += titleHeight_;
    }
    p.setFont(uiFont(11.5));
    p.setPen(t.textSecondary);
    for (const QString &line : lines_) {
      p.drawText(QRect(textX, y, textWidth, lineHeight_), Qt::AlignLeft | Qt::AlignVCenter, line);
      y += lineHeight_;
    }
  }

  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
    updateButtons();
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton) {
      if (onActivate) onActivate();
      event->accept();
      return;
    }
    QWidget::mousePressEvent(event);
  }

private:
  void recomputeLayout(int width)
  {
    const int textWidth = width - 58 - 16;
    lines_ = wrapNotificationText(message_, uiFont(11.5), qMax(60, textWidth));
    const QFontMetrics fm(uiFont(11.5));
    lineHeight_ = int(fm.height() * 1.24);
    titleHeight_ = title_.isEmpty() ? 0 : QFontMetrics(uiFont(12.5, QFont::DemiBold)).height() + 2;
    const int actionBlock = actionText_.isEmpty() ? 0 : (10 + 28);
    height_ = 14 + titleHeight_ + lines_.size() * lineHeight_ + actionBlock + 14;
    height_ = qMax(62, height_);
    width_ = width;
  }

  void updateButtons()
  {
    if (closeButton_) closeButton_->move(width() - 34, 10);
    if (actionButton_) {
      const QFontMetrics fm(uiFont(11, QFont::DemiBold));
      const int actionWidth = qMin(width() - 58 - 16, qMax(84, fm.horizontalAdvance(actionText_) + 34));
      actionButton_->setGeometry(58, height() - 14 - 28, actionWidth, 28);
    }
  }

  QString id_, title_, message_, actionText_, actionId_;
  NotificationKind kind_ = NotificationKind::Info;
  int timeoutMs_ = 0;
  int remainingMs_ = 0;
  int width_ = 400;
  int height_ = 80;
  int titleHeight_ = 0;
  int lineHeight_ = 16;
  QStringList lines_;
  QTimer *timer_ = nullptr;
  QGraphicsOpacityEffect *effect_ = nullptr;
  QPushButton *actionButton_ = nullptr;
  IconButton *closeButton_ = nullptr;
  bool fading_ = false;
  qreal slideOffset_ = 0.0;
};

// ---------------------------------------------------------- NotificationCenter
NotificationCenter::NotificationCenter(QWidget *parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("notificationCenter"));
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(margin_, margin_, margin_, margin_);
  layout->setSpacing(8);
  layout->setAlignment(Qt::AlignTop | Qt::AlignRight);
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
    for (Card *card : cards_) {
      card->applyButtonStyle();
      card->update();
    }
  });
}

QString NotificationCenter::notify(const QString &title, const QString &message, NotificationKind kind,
                                   const QString &actionText, const QString &actionId, int timeoutMs)
{
  for (Card *card : cards_) {
    if (card->title() == title && card->message() == message) return card->id();
  }
  auto *layout = qobject_cast<QVBoxLayout *>(this->layout());
  if (!layout) return QString();
  if (cards_.size() >= 4) removeCard(cards_.first(), false, false);

  const QString id = QStringLiteral("notice-%1").arg(nextId_++);
  auto *card = new Card(id, title, message, kind, actionText, actionId, timeoutMs, this);
  card->onClose = [this, card] { removeCard(card, true, true); };
  card->onExpired = [this, card] { removeCard(card, true, true); };
  card->onAction = [this, card] {
    const QString action = card->actionId();
    emit actionTriggered(action);
    removeCard(card, true, true);
  };
  card->onActivate = [this, id] { emit clicked(id); };
  const int available = parentWidget() ? parentWidget()->width() - 2 * margin_ : 400;
  card->setAvailableWidth(available);
  cards_.append(card);
  layout->addWidget(card, 0, Qt::AlignRight);
  card->showAnimated();
  reposition();
  return id;
}

QString NotificationCenter::notify(const QString &title, const QString &message, const QString &kind,
                                   const QString &actionText, const QString &actionId, int timeoutMs)
{
  return notify(title, message, notificationKindFromString(kind), actionText, actionId, timeoutMs);
}

void NotificationCenter::removeCard(Card *card, bool emitDismissed, bool animate)
{
  if (!card) return;
  const int index = cards_.indexOf(card);
  if (index < 0) return;
  cards_.removeAt(index);
  if (emitDismissed) emit dismissed(card->id());
  if (animate && uiAnimationsEnabled()) {
    card->fadeOut([this, card] {
      if (layout()) layout()->removeWidget(card);
      card->deleteLater();
      reposition();
    });
  } else {
    if (layout()) layout()->removeWidget(card);
    card->deleteLater();
    reposition();
  }
}

void NotificationCenter::clearAll()
{
  if (auto *layout = this->layout()) {
    for (Card *card : cards_) {
      card->hide();
      card->deleteLater();
    }
    cards_.clear();
    while (QLayoutItem *item = layout->takeAt(0)) delete item;
  }
}

int NotificationCenter::activeCount() const
{
  return cards_.size();
}

void NotificationCenter::reposition()
{
  QWidget *parent = parentWidget();
  if (!parent) return;
  const QRect area = parent->rect();
  const int width = qBound(0, qMin(area.width(), 400 + 2 * margin_), qMax(0, area.width()));
  const int available = qMax(0, width - 2 * margin_);
  int contentHeight = 0;
  if (!cards_.isEmpty()) {
    contentHeight = 2 * margin_;
    for (int i = 0; i < cards_.size(); ++i) {
      Card *card = cards_.at(i);
      card->setAvailableWidth(available);
      contentHeight += card->height();
      if (i + 1 < cards_.size()) contentHeight += 8;
    }
  }
  const QRect target(qMax(0, area.width() - width), 0, width, contentHeight);
  if (geometry() != target) setGeometry(target);
  if (auto *layout = qobject_cast<QVBoxLayout *>(this->layout())) {
    layout->setContentsMargins(margin_, margin_, margin_, margin_);
  }
  raise();
}

} // namespace lazycoder

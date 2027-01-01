#include "ui/audiowidgets.h"

#include "core/theme.h"
#include "ui/glass_surfaces.h"
#include "ui/glass_prompts.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QComboBox>
#include <QDir>
#include <QEvent>
#include <QEventLoop>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

namespace lazycoder::audio {

namespace {

QColor mixColor(const QColor &from, const QColor &to, qreal t)
{
  const qreal k = qBound<qreal>(0.0, t, 1.0);
  return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * k,
                          from.greenF() + (to.greenF() - from.greenF()) * k,
                          from.blueF() + (to.blueF() - from.blueF()) * k,
                          from.alphaF() + (to.alphaF() - from.alphaF()) * k);
}

QString cssColor(const QColor &c)
{
  if (c.alpha() == 255) return c.name();
  return QStringLiteral("rgba(%1,%2,%3,%4)")
      .arg(c.red())
      .arg(c.green())
      .arg(c.blue())
      .arg(c.alpha());
}

QString comboStyle()
{
  const Theme &t = theme();
  return QStringLiteral(
      "QComboBox{background:%1;color:%2;border:1px solid %3;border-radius:7px;"
      "padding:6px 9px;font-size:12px;}"
      "QComboBox::drop-down{border:0;width:22px;}"
      "QComboBox QAbstractItemView{background:%1;color:%2;border:1px solid %3;"
      "selection-background-color:%4;selection-color:%5;outline:0;}")
      .arg(t.bgElevated.name(), t.textPrimary.name(), t.borderStrong.name(),
           t.violet.name(), t.selectionFg.name());
}

QString searchStyle()
{
  const Theme &t = theme();
  return QStringLiteral(
      "QLineEdit{background:%1;color:%2;border:1px solid %3;border-radius:7px;"
      "padding:5px 9px;font-size:11.5px;}"
      "QLineEdit:focus{border-color:%4;}")
      .arg(cssColor(t.bgElevated), cssColor(t.textPrimary), cssColor(t.borderTertiary),
           cssColor(t.violetFocus));
}

QString packListStyle()
{
  const Theme &t = theme();
  return QStringLiteral(
      "QListWidget{background:%1;color:%2;border:1px solid %3;border-radius:8px;"
      "padding:2px;outline:0;}"
      "QScrollBar:vertical{width:6px;background:transparent;margin:2px 0;}"
      "QScrollBar::handle:vertical{background:%4;border-radius:3px;min-height:24px;}"
      "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}")
      .arg(cssColor(t.bgElevated), cssColor(t.textPrimary), cssColor(t.borderStrong),
           cssColor(t.borderStrong));
}

class PackListDelegate : public QStyledItemDelegate {
public:
  explicit PackListDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}

  QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
  {
    return QSize(option.rect.width(), 30);
  }

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override
  {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(option.rect).adjusted(2, 1, -2, -1);
    const bool checked = index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
    const bool hovered = option.state.testFlag(QStyle::State_MouseOver);
    const bool focused = option.state.testFlag(QStyle::State_HasFocus);

    if (checked) {
      painter->setPen(QPen(t.alpha(t.violet, hovered ? 0.55 : 0.30), 1));
      painter->setBrush(t.alpha(t.violet, hovered ? 0.16 : 0.10));
      painter->drawRoundedRect(r, 6, 6);
    } else if (hovered) {
      painter->setPen(Qt::NoPen);
      painter->setBrush(t.bgHover);
      painter->drawRoundedRect(r, 6, 6);
    } else if (focused) {
      painter->setPen(QPen(t.violetFocus, 1));
      painter->setBrush(Qt::NoBrush);
      painter->drawRoundedRect(r, 6, 6);
    }

    const qreal boxSize = 15.0;
    const QRectF box(r.left() + 8, r.center().y() - boxSize / 2.0, boxSize, boxSize);
    if (checked) {
      painter->setPen(QPen(t.violet, 1.2));
      painter->setBrush(t.violet);
      painter->drawRoundedRect(box, 4, 4);
      QPainterPath check;
      check.moveTo(box.left() + 3.6, box.center().y() + 0.2);
      check.lineTo(box.left() + 6.4, box.bottom() - 4.0);
      check.lineTo(box.right() - 3.3, box.top() + 4.0);
      painter->setPen(QPen(t.violetFg, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter->setBrush(Qt::NoBrush);
      painter->drawPath(check);
    } else {
      painter->setPen(QPen(hovered ? t.violetFocus : t.borderStrong, 1.2));
      painter->setBrush(t.bgElevated);
      painter->drawRoundedRect(box, 4, 4);
    }

    const QString title = index.data(Qt::UserRole + 2).toString();
    const QString sizeText = index.data(Qt::UserRole + 3).toString();
    const bool installed = index.data(Qt::UserRole + 4).toBool();

    qreal rightEdge = r.right() - 9;
    QFont badgeFont = uiFont(9.5, QFont::DemiBold);
    QFontMetrics badgeFm(badgeFont);
    if (installed) {
      const QString badge = QStringLiteral("Installed");
      const qreal bw = badgeFm.horizontalAdvance(badge) + 12;
      const QRectF badgeRect(rightEdge - bw, r.center().y() - 8.5, bw, 17);
      painter->setPen(QPen(t.alpha(t.violet, 0.45), 1));
      painter->setBrush(t.alpha(t.violet, 0.14));
      painter->drawRoundedRect(badgeRect, 8.5, 8.5);
      painter->setFont(badgeFont);
      painter->setPen(t.violetHover);
      painter->drawText(badgeRect, Qt::AlignCenter, badge);
      rightEdge = badgeRect.left() - 8;
    }

    QFont sizeFont = uiFont(10.5);
    QFontMetrics sizeFm(sizeFont);
    const qreal sizeW = sizeFm.horizontalAdvance(sizeText);
    painter->setFont(sizeFont);
    painter->setPen(t.textMuted);
    painter->drawText(QRectF(rightEdge - sizeW, r.top(), sizeW, r.height()),
                      Qt::AlignRight | Qt::AlignVCenter, sizeText);
    rightEdge -= sizeW + 10;

    QFont titleFont = uiFont(11.5, checked ? QFont::Medium : QFont::Normal);
    QFontMetrics titleFm(titleFont);
    const qreal titleLeft = box.right() + 9;
    const qreal maxTitleW = qMax<qreal>(40, rightEdge - titleLeft);
    painter->setFont(titleFont);
    painter->setPen(checked ? t.textPrimary : t.textSecondary);
    painter->drawText(QRectF(titleLeft, r.top(), maxTitleW, r.height()),
                      Qt::AlignLeft | Qt::AlignVCenter,
                      titleFm.elidedText(title, Qt::ElideRight, int(maxTitleW)));

    painter->restore();
  }
};

class RowToggleFilter : public QObject {
public:
  explicit RowToggleFilter(QListWidget *list) : QObject(list), list_(list) {}

protected:
  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (!list_ || watched != list_->viewport() || event->type() != QEvent::MouseButtonRelease)
      return QObject::eventFilter(watched, event);
    auto *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() != Qt::LeftButton) return QObject::eventFilter(watched, event);
    const QModelIndex index = list_->indexAt(mouse->pos());
    if (!index.isValid()) return QObject::eventFilter(watched, event);
    QListWidgetItem *item = list_->itemFromIndex(index);
    if (!item || !(item->flags() & Qt::ItemIsUserCheckable)) return QObject::eventFilter(watched, event);
    const QRect itemRect = list_->visualRect(index);
    const QRect indicatorRect(itemRect.left() + 6, itemRect.top() + 2, 26, itemRect.height() - 4);
    if (!indicatorRect.contains(mouse->pos())) {
      item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
      return true;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  QListWidget *list_ = nullptr;
};

QLabel *mutedText(const QString &text, QWidget *parent, int size = 12)
{
  auto *label = new QLabel(text, parent);
  label->setFont(uiFont(size));
  label->setWordWrap(true);
  QPalette palette = label->palette();
  palette.setColor(QPalette::WindowText, theme().textSecondary);
  label->setPalette(palette);
  return label;
}

class ComputeOptionRow : public QAbstractButton {
public:
  ComputeOptionRow(ComputeMode mode, const QString &title, const QString &description,
                   QWidget *parent = nullptr)
      : QAbstractButton(parent), title_(title), description_(description)
  {
    setObjectName(QStringLiteral("audioCompute_") + computeModeKey(mode));
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setFixedHeight(40);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName(title);
    setToolTip(description);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const bool checked = isChecked();
    const bool hot = underMouse() || hasFocus();
    painter.setPen(QPen(checked ? t.violet : (hot ? t.violetFocus : t.borderTertiary), 1));
    painter.setBrush(checked ? t.alpha(t.violet, 0.14) : (hot ? t.bgHover : t.bgElevated));
    painter.drawRoundedRect(r, 8, 8);

    const QRectF radio(12, (height() - 14) / 2.0, 14, 14);
    painter.setPen(QPen(checked ? t.violet : t.textMuted, 1.4));
    painter.setBrush(checked ? t.violet : Qt::NoBrush);
    painter.drawEllipse(radio);
    if (checked) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.violetFg);
      painter.drawEllipse(radio.center(), 3, 3);
    }

    const qreal textX = 36;
    const qreal textW = width() - textX - 12;
    painter.setFont(uiFont(12, QFont::DemiBold));
    painter.setPen(checked ? t.textPrimary : t.textSecondary);
    painter.drawText(QRectF(textX, 6, textW, 16), Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(uiFont(12, QFont::DemiBold)).elidedText(title_, Qt::ElideRight, int(textW)));
    painter.setFont(uiFont(10.5));
    painter.setPen(checked ? t.textSecondary : t.textMuted);
    painter.drawText(QRectF(textX, 22, textW, 17), Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(uiFont(10.5)).elidedText(description_, Qt::ElideRight, int(textW)));
    if (hasFocus()) {
      painter.setPen(QPen(t.violetFocus, 1.25));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(r.adjusted(1.5, 1.5, -1.5, -1.5), 7, 7);
    }
  }

private:
  QString title_;
  QString description_;
};

} // namespace

MicButton::MicButton(QWidget *parent) : QAbstractButton(parent)
{
  setObjectName(QStringLiteral("audioMicButton"));
  setFixedSize(28, 28);
  setCursor(Qt::PointingHandCursor);
  setAttribute(Qt::WA_Hover);
  setFocusPolicy(Qt::StrongFocus);
  setAccessibleName(QStringLiteral("Voice input"));
  setToolTip(QStringLiteral("Voice input (TinyASR)"));
  repaintOnThemeChange(this);
}

void MicButton::setActive(bool active)
{
  if (active_ == active) return;
  active_ = active;
  setAccessibleDescription(active ? QStringLiteral("Listening — click to stop") : QString());
  update();
}

void MicButton::setBusy(bool busy)
{
  if (busy_ == busy) return;
  busy_ = busy;
  update();
}

void MicButton::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  if (isDown()) {
    painter.translate(r.center());
    painter.scale(0.94, 0.94);
    painter.translate(-r.center());
  }
  if (active_) {
    QLinearGradient gradient(r.topLeft(), r.topRight());
    gradient.setColorAt(0, t.violetGradientStart);
    gradient.setColorAt(1, t.violet);
    painter.setPen(QPen(t.violetFocus, 1.2));
    painter.setBrush(gradient);
    painter.drawEllipse(r);
    painter.setPen(QPen(t.alpha(t.violet, 0.35), 1.4));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(r.adjusted(-1.5, -1.5, 1.5, 1.5));
  } else {
    if (!backdrop::surface(this, painter, r, r.width() / 2, backdrop::Level::Control)) {
      painter.setPen(QPen(mixColor(t.borderStrong, t.violetFocus, hovered_ ? 0.5 : 0.0), 1));
      painter.setBrush(mixColor(t.bgElevated, t.bgHover, hovered_ ? 1.0 : 0.0));
      painter.drawEllipse(r);
    }
  }
  const QColor ink = active_ ? t.violetFg : (hovered_ ? t.textPrimary : t.textSecondary);
  if (busy_ && !active_) painter.setOpacity(0.55);
  paintIcon(painter, QStringLiteral("microphone"), QRectF(6, 6, 16, 16), ink, 1.7);
  painter.setOpacity(1.0);
  if (busy_ && !active_) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.violet);
    painter.drawEllipse(QPointF(width() - 6.5, 6.5), 2.2, 2.2);
  }
  if (keyboardFocus_) {
    painter.setPen(QPen(t.violetFocus, 1.4));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75));
  }
}

void MicButton::enterEvent(QEnterEvent *event)
{
  hovered_ = true;
  update();
  QAbstractButton::enterEvent(event);
}

void MicButton::leaveEvent(QEvent *event)
{
  hovered_ = false;
  update();
  QAbstractButton::leaveEvent(event);
}

void MicButton::mousePressEvent(QMouseEvent *event)
{
  if (event->button() == Qt::RightButton) {
    emit settingsRequested();
    event->accept();
    return;
  }
  QAbstractButton::mousePressEvent(event);
}

void MicButton::focusInEvent(QFocusEvent *event)
{
  QAbstractButton::focusInEvent(event);
  keyboardFocus_ = isKeyboardFocusReason(event->reason());
  update();
}

void MicButton::focusOutEvent(QFocusEvent *event)
{
  QAbstractButton::focusOutEvent(event);
  keyboardFocus_ = false;
  update();
}

AudioWaveWidget::AudioWaveWidget(QWidget *parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("audioWaveWidget"));
  setAttribute(Qt::WA_TransparentForMouseEvents);
  setFixedHeight(26);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  history_.fill(0.0, 36);
  timer_.setInterval(33);
  connect(&timer_, &QTimer::timeout, this, &AudioWaveWidget::tick);
  repaintOnThemeChange(this);
}

QSize AudioWaveWidget::sizeHint() const { return QSize(140, 26); }

void AudioWaveWidget::setActive(bool active)
{
  if (active_ == active) return;
  active_ = active;
  if (!active_) {
    level_ = 0.0;
    history_.fill(0.0);
  }
  updateTimer();
  update();
}

void AudioWaveWidget::setLevel(qreal level)
{
  level_ = qBound<qreal>(0.0, level, 1.0);
  if (!timer_.isActive()) update();
}

void AudioWaveWidget::updateTimer()
{
  if (active_ && isVisible() && uiAnimationsEnabled()) {
    if (!timer_.isActive()) timer_.start();
  } else {
    timer_.stop();
  }
}

void AudioWaveWidget::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  updateTimer();
}

void AudioWaveWidget::hideEvent(QHideEvent *event)
{
  timer_.stop();
  QWidget::hideEvent(event);
}

void AudioWaveWidget::tick()
{
  phase_ = (phase_ + 1) % 3600;
  if (history_.size() >= 36) history_.remove(0, history_.size() - 35);
  history_.append(level_);
  level_ *= 0.9;
  update();
}

void AudioWaveWidget::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const int bars = qMax(1, qMin(int(history_.size()), qMax(1, width() / 6)));
  const qreal barW = 3.0;
  const qreal gap = (width() - bars * barW) / qMax(1, bars - 1);
  const qreal centerY = height() / 2.0;
  const qreal maxH = height() - 4.0;
  for (int i = 0; i < bars; ++i) {
    const int hi = history_.size() - bars + i;
    const qreal raw = hi >= 0 ? history_.at(hi) : 0.0;
    const qreal motion = active_
        ? 0.10 + 0.10 * (0.5 + 0.5 * std::sin(phase_ * 0.22 + i * 0.55))
        : 0.0;
    const qreal amp = qBound<qreal>(0.0, qMax(raw, motion), 1.0);
    const qreal h = qMax<qreal>(2.0, amp * maxH);
    const qreal x = i * (barW + gap);
    const QRectF bar(x, centerY - h / 2.0, barW, h);
    const QColor color = mixColor(t.textMuted, t.violetHover, active_ ? 0.35 + 0.65 * amp : 0.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(bar, barW / 2.0, barW / 2.0);
  }
}

AudioDownloadBar::AudioDownloadBar(QWidget *parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("audioDownloadBar"));
  setFixedHeight(42);
  hide();
  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(34, 0, 8, 0);
  layout->setSpacing(6);
  label_ = new QLabel(this);
  label_->setFont(uiFont(12, QFont::Medium));
  label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  label_->setTextInteractionFlags(Qt::NoTextInteraction);
  layout->addWidget(label_, 1);
  close_ = new IconButton(QStringLiteral("close"), 11, this);
  close_->setObjectName(QStringLiteral("audioDownloadClose"));
  close_->setFixedSize(22, 22);
  close_->setToolTip(QStringLiteral("Close"));
  close_->setAccessibleName(QStringLiteral("Close download notification"));
  connect(close_, &QAbstractButton::clicked, this, &AudioDownloadBar::closeRequested);
  layout->addWidget(close_, 0, Qt::AlignVCenter);
  repaintOnThemeChange(this);
}

void AudioDownloadBar::setTextAndState(const QString &text, bool error, bool complete)
{
  error_ = error;
  complete_ = complete;
  label_->setText(text);
  label_->setAccessibleName(text);
  show();
  update();
}

void AudioDownloadBar::showProgress(qint64 received, qint64 total, const QString &fileName)
{
  progress_ = total > 0 ? qBound<qreal>(0.0, qreal(received) / qreal(total), 1.0) : 0.0;
  showProgressTrack_ = true;
  const QString percent = QString::number(qRound(progress_ * 100.0)) + QLatin1Char('%');
  QString text = QStringLiteral("Downloading TinyASR · %1 · %2 / %3")
                     .arg(percent, formatAudioBytes(received), formatAudioBytes(total));
  if (!fileName.isEmpty()) text = QStringLiteral("Downloading %1 · %2 · %3 / %4")
                                       .arg(fileName, percent, formatAudioBytes(received),
                                            formatAudioBytes(total));
  setTextAndState(text, false, false);
}

void AudioDownloadBar::showMessage(const QString &text, bool error, bool complete)
{
  showProgressTrack_ = complete;
  if (complete) progress_ = 1.0;
  setTextAndState(text, error, complete);
}

void AudioDownloadBar::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  const QColor border = error_ ? t.alpha(t.danger, 0.7)
      : complete_ ? t.alpha(t.violet, 0.7) : t.borderTertiary;
  painter.setPen(QPen(border, 1));
  painter.setBrush(t.bgElevated);
  painter.drawRoundedRect(r, 9, 9);
  const QColor iconColor = error_ ? t.danger : complete_ ? t.violetHover : t.violet;
  const QString icon = error_ ? QStringLiteral("alert")
      : complete_ ? QStringLiteral("check-circle") : QStringLiteral("download");
  paintIcon(painter, icon, QRectF(11, (height() - 15) / 2.0, 15, 15), iconColor, 1.6);
  if (label_) {
    const QColor textColor = error_ ? t.danger : t.textPrimary;
    QPalette palette = label_->palette();
    if (palette.color(QPalette::WindowText) != textColor) {
      palette.setColor(QPalette::WindowText, textColor);
      label_->setPalette(palette);
    }
  }
  if (showProgressTrack_) {
    const qreal trackY = height() - 6.5;
    const qreal trackX = 12;
    const qreal trackW = width() - 24;
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.fillTertiary);
    painter.drawRoundedRect(QRectF(trackX, trackY, trackW, 3), 1.5, 1.5);
    if (progress_ > 0.0) {
      painter.setBrush(error_ ? t.danger : t.violet);
      painter.drawRoundedRect(QRectF(trackX, trackY, trackW * qBound<qreal>(0.0, progress_, 1.0), 3),
                              1.5, 1.5);
    }
  }
}

bool showAudioSetupDialog(QWidget *parent, const HardwareInfo &hardware,
                          const AudioPreferences &preferences, bool installed,
                          bool downloading, qreal downloadProgress,
                          AudioSetupResult *result)
{
  AudioSetupResult local;
  if (!result) result = &local;
  *result = AudioSetupResult{};
  QWidget *host = parent ? (parent->window() ? parent->window() : parent) : nullptr;
  if (!host) return false;

  auto *dialog = new GlassDialog(host);
  dialog->setCardWidth(620);
  dialog->setObjectName(QStringLiteral("audioSetupDialog"));
  dialog->setTitle(QStringLiteral("Enable voice input with TinyASR"));
  dialog->setDescription(QStringLiteral(
      "On-device speech recognition from Telegram Messenger. Select multiple language packs "
      "to combine them — LazyCoder detects which language you speak locally."));

  auto *content = new QWidget(dialog);
  content->setMinimumWidth(560);
  auto *layout = new QVBoxLayout(content);
  layout->setContentsMargins(0, 2, 0, 0);
  layout->setSpacing(5);

  auto *links = new QLabel(
      QStringLiteral("<a href=\"%1\">Hugging Face model page</a> &nbsp;·&nbsp; "
                     "<a href=\"%2\">GitHub</a> &nbsp;·&nbsp; %3")
          .arg(tinyAsrModelPageUrl(), tinyAsrModelRepoUrl(), tinyAsrLicenseLabel()),
      content);
  links->setOpenExternalLinks(true);
  links->setTextFormat(Qt::RichText);
  links->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
  links->setFont(uiFont(10.5));
  links->setCursor(Qt::PointingHandCursor);
  {
    QPalette palette = links->palette();
    palette.setColor(QPalette::WindowText, theme().textSecondary);
    palette.setColor(QPalette::Link, theme().violetHover);
    links->setPalette(palette);
  }
  layout->addWidget(links);

  auto *modelHeaderRow = new QHBoxLayout;
  modelHeaderRow->setContentsMargins(0, 2, 0, 0);
  auto *modelTitle = new QLabel(QStringLiteral("LANGUAGE PACKS (SELECT ONE OR MORE)"), content);
  modelTitle->setFont(uiFont(9.5, QFont::DemiBold));
  {
    QPalette palette = modelTitle->palette();
    palette.setColor(QPalette::WindowText, theme().textMuted);
    modelTitle->setPalette(palette);
  }
  auto *selectedCountLabel = new QLabel(content);
  selectedCountLabel->setFont(uiFont(10, QFont::Medium));
  {
    QPalette palette = selectedCountLabel->palette();
    palette.setColor(QPalette::WindowText, theme().violetHover);
    selectedCountLabel->setPalette(palette);
  }
  modelHeaderRow->addWidget(modelTitle);
  modelHeaderRow->addStretch(1);
  modelHeaderRow->addWidget(selectedCountLabel);
  layout->addLayout(modelHeaderRow);

  auto *packSearch = new QLineEdit(content);
  packSearch->setObjectName(QStringLiteral("audioPackSearch"));
  packSearch->setPlaceholderText(QStringLiteral("Filter language packs or languages (e.g. Tamil, English, Hindi)…"));
  packSearch->setClearButtonEnabled(true);
  packSearch->setStyleSheet(searchStyle());
  packSearch->setFont(uiFont(11));
  layout->addWidget(packSearch);

  auto *packList = new QListWidget(content);
  packList->setObjectName(QStringLiteral("audioModelPackList"));
  packList->setFont(uiFont(11.5));
  packList->setStyleSheet(packListStyle());
  packList->setItemDelegate(new PackListDelegate(packList));
  packList->setFixedHeight(128);
  packList->setUniformItemSizes(true);
  packList->setMouseTracking(true);
  packList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  packList->setSelectionMode(QAbstractItemView::NoSelection);
  packList->setFocusPolicy(Qt::StrongFocus);
  packList->viewport()->setCursor(Qt::PointingHandCursor);
  packList->viewport()->installEventFilter(new RowToggleFilter(packList));

  const QStringList initialPacks = normalizeAudioPackIds(preferences.packIds, preferences.packId);
  for (const TinyAsrPack &pack : tinyAsrPacks()) {
    const bool packOnDisk = isTinyAsrPackInstalled(pack.id);
    const QString sizeStr = formatAudioBytes(pack.compressedBytes);
    auto *item = new QListWidgetItem(pack.title, packList);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    item->setData(Qt::UserRole, pack.id);
    QStringList searchTerms;
    searchTerms.append(pack.id);
    searchTerms.append(pack.title);
    for (const ModelLanguage &lang : pack.languages) {
      searchTerms.append(lang.name);
      searchTerms.append(lang.code);
    }
    item->setData(Qt::UserRole + 1, searchTerms.join(QLatin1Char(' ')).toLower());
    item->setData(Qt::UserRole + 2, pack.title);
    item->setData(Qt::UserRole + 3, sizeStr);
    item->setData(Qt::UserRole + 4, packOnDisk);
    item->setCheckState(initialPacks.contains(pack.id) ? Qt::Checked : Qt::Unchecked);
    item->setToolTip(QStringLiteral("%1 (%2%3)")
                         .arg(pack.title, sizeStr,
                              packOnDisk ? QStringLiteral(" · Installed") : QString()));
  }
  layout->addWidget(packList);

  auto *selectedSummaryLabel = mutedText(QString(), content, 10);
  selectedSummaryLabel->setObjectName(QStringLiteral("audioSelectedPacksLabel"));
  layout->addWidget(selectedSummaryLabel);

  auto *langRow = new QHBoxLayout;
  langRow->setContentsMargins(0, 1, 0, 0);
  langRow->setSpacing(8);
  auto *langLabel = mutedText(QStringLiteral("Spoken language"), content, 11);
  langLabel->setFixedWidth(104);
  auto *languageCombo = new QComboBox(content);
  languageCombo->setObjectName(QStringLiteral("audioLanguageCombo"));
  languageCombo->setFont(uiFont(11.5));
  languageCombo->setStyleSheet(comboStyle());
  languageCombo->setCursor(Qt::PointingHandCursor);
  languageCombo->view()->setCursor(Qt::PointingHandCursor);
  languageCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  langRow->addWidget(langLabel);
  langRow->addWidget(languageCombo, 1);
  layout->addLayout(langRow);

  auto *sizeLabel = mutedText(QString(), content, 10);
  sizeLabel->setObjectName(QStringLiteral("audioModelSizeLabel"));
  layout->addWidget(sizeLabel);

  auto *hardwareTitle = new QLabel(QStringLiteral("DETECTED HARDWARE"), content);
  hardwareTitle->setFont(uiFont(9.5, QFont::DemiBold));
  {
    QPalette palette = hardwareTitle->palette();
    palette.setColor(QPalette::WindowText, theme().textMuted);
    hardwareTitle->setPalette(palette);
  }
  layout->addSpacing(1);
  layout->addWidget(hardwareTitle);
  auto *hardwareLabel = mutedText(
      QStringList{hardware.cpuSummary(), hardware.memorySummary()}.join(QStringLiteral(" · ")),
      content, 10.5);
  hardwareLabel->setObjectName(QStringLiteral("audioHardwareLabel"));
  layout->addWidget(hardwareLabel);
  auto *gpuLabel = mutedText(QStringLiteral("GPU: %1").arg(hardware.gpuSummary()), content, 10.5);
  gpuLabel->setObjectName(QStringLiteral("audioGpuLabel"));
  layout->addWidget(gpuLabel);
  if (!hardware.gpuDetected || !tinyAsrGpuSupported()) {
    auto *note = mutedText(
        hardware.gpuDetected
            ? QStringLiteral("TinyASR currently runs on CPU SIMD; GPU and Hybrid modes use CPU fallback.")
            : QStringLiteral("No GPU detected — TinyASR runs on CPU SIMD."),
        content, 10);
    note->setObjectName(QStringLiteral("audioHardwareNote"));
    layout->addWidget(note);
  }

  auto *computeTitle = new QLabel(QStringLiteral("COMPUTE MODE"), content);
  computeTitle->setFont(uiFont(9.5, QFont::DemiBold));
  {
    QPalette palette = computeTitle->palette();
    palette.setColor(QPalette::WindowText, theme().textMuted);
    computeTitle->setPalette(palette);
  }
  layout->addSpacing(1);
  layout->addWidget(computeTitle);

  QVector<ComputeOptionRow *> modeRows;
  ComputeMode selectedMode = computeModeFromKey(preferences.computeMode);
  for (ComputeMode mode : {ComputeMode::Cpu, ComputeMode::Gpu, ComputeMode::Hybrid}) {
    auto *row = new ComputeOptionRow(mode, computeModeLabel(mode),
                                     computeModeDescription(mode, hardware), content);
    row->setChecked(mode == selectedMode);
    QObject::connect(row, &QAbstractButton::clicked, content, [row, &modeRows, &selectedMode] {
      selectedMode = computeModeFromKey(row->objectName().section(QLatin1Char('_'), 1));
      for (ComputeOptionRow *other : modeRows) other->setChecked(other == row);
    });
    modeRows.append(row);
    layout->addWidget(row);
  }

  auto *statusLabel = mutedText(QString(), content, 11);
  statusLabel->setObjectName(QStringLiteral("audioSetupStatusLabel"));
  statusLabel->hide();
  layout->addWidget(statusLabel);

  auto *cancel = new GlassButton(downloading ? QStringLiteral("Close") : QStringLiteral("Not now"), dialog);
  auto *accept = new GlassButton(QStringLiteral("Download & install"), dialog);
  accept->setObjectName(QStringLiteral("audioSetupAccept"));
  cancel->setObjectName(QStringLiteral("audioSetupCancel"));
  accept->setPrimary(true);
  dialog->setActions({cancel, accept});
  dialog->setControlled(true);
  QObject::connect(dialog, &GlassDialog::openChangeRequested, dialog, &GlassDialog::setOpen);

  auto checkedPackIds = [packList] {
    QStringList ids;
    for (int i = 0; i < packList->count(); ++i) {
      QListWidgetItem *item = packList->item(i);
      if (item && item->checkState() == Qt::Checked) ids.append(item->data(Qt::UserRole).toString());
    }
    return ids;
  };

  int previousPackCount = initialPacks.size();
  bool initialRefresh = true;
  auto refreshModelInfo = [&] {
    const QStringList selectedPacks = checkedPackIds();
    const QStringList combinedLanguages = languagesForPacks(selectedPacks);
    const QString previousLanguage = initialRefresh
        ? preferences.language
        : languageCombo->currentData().toString();
    const bool becameMultiPack = !initialRefresh && previousPackCount <= 1 && selectedPacks.size() > 1;
    initialRefresh = false;
    previousPackCount = selectedPacks.size();

    languageCombo->blockSignals(true);
    languageCombo->clear();
    if (combinedLanguages.size() > 1) {
      const QString autoLabel = selectedPacks.size() > 1
          ? QStringLiteral("Auto-detect from selected packs (recommended)")
          : QStringLiteral("Auto-detect in this pack");
      languageCombo->addItem(autoLabel, QStringLiteral("auto"));
    }
    for (const QString &code : combinedLanguages) {
      languageCombo->addItem(
          QStringLiteral("%1 (%2)").arg(languageDisplayName(code), code), code);
    }
    int langIndex = -1;
    if (becameMultiPack || (isAudioLanguageAuto(previousLanguage) && combinedLanguages.size() > 1)) {
      langIndex = languageCombo->findData(QStringLiteral("auto"));
    } else {
      langIndex = languageCombo->findData(previousLanguage);
    }
    if (langIndex < 0 && selectedPacks.size() > 1) {
      langIndex = languageCombo->findData(QStringLiteral("auto"));
    }
    languageCombo->setCurrentIndex(langIndex >= 0 ? langIndex : 0);
    languageCombo->setEnabled(!selectedPacks.isEmpty());
    languageCombo->blockSignals(false);

    if (selectedPacks.isEmpty()) {
      selectedCountLabel->setText(QStringLiteral("0 selected"));
      selectedSummaryLabel->setText(QStringLiteral("Selected: none — pick at least one language pack."));
      sizeLabel->setText(QStringLiteral("Stored locally in %1").arg(audioDataDir()));
      accept->setText(QStringLiteral("Select a language pack"));
      accept->setEnabled(false);
      statusLabel->setText(QStringLiteral("Select at least one language pack to enable voice input."));
      statusLabel->show();
      return;
    }

    selectedCountLabel->setText(
        selectedPacks.size() == 1
            ? QStringLiteral("1 selected")
            : QStringLiteral("%1 selected · Auto-ID").arg(selectedPacks.size()));
    QStringList langNames;
    for (const QString &code : combinedLanguages) langNames.append(languageDisplayName(code));
    QString preview = langNames.join(QStringLiteral(", "));
    if (preview.size() > 96) preview = preview.left(93) + QStringLiteral("…");
    selectedSummaryLabel->setText(
        QStringLiteral("Combined: %1 %2 · %3")
            .arg(selectedPacks.size())
            .arg(selectedPacks.size() == 1 ? QStringLiteral("pack") : QStringLiteral("packs"),
                 preview));

    const QStringList missingPacks = missingTinyAsrPackIds(selectedPacks);
    const int alreadyInstalledCount = selectedPacks.size() - missingPacks.size();
    const qint64 missingPackBytes = tinyAsrPacksDownloadBytes(selectedPacks);
    const qint64 missingSupportBytes = tinyAsrSupportMissingDownloadBytes();
    const qint64 totalDownload = missingPackBytes + missingSupportBytes;
    const bool allInstalled = missingPacks.isEmpty() && isTinyAsrRuntimeInstalled();

    if (allInstalled) {
      sizeLabel->setText(
          QStringLiteral("All %1 selected %2 installed locally in %3")
              .arg(selectedPacks.size())
              .arg(selectedPacks.size() == 1 ? QStringLiteral("pack is") : QStringLiteral("packs are"),
                   audioDataDir()));
    } else {
      QStringList parts;
      if (!missingPacks.isEmpty()) {
        parts.append(QStringLiteral("%1 new %2 %3")
                         .arg(missingPacks.size())
                         .arg(missingPacks.size() == 1 ? QStringLiteral("pack") : QStringLiteral("packs"),
                              formatAudioBytes(missingPackBytes)));
      }
      if (alreadyInstalledCount > 0) {
        parts.append(QStringLiteral("%1 already installed").arg(alreadyInstalledCount));
      }
      if (missingSupportBytes > 0) {
        parts.append(QStringLiteral("VAD, punctuation and language ID %1")
                         .arg(formatAudioBytes(missingSupportBytes)));
      } else {
        parts.append(QStringLiteral("support files ready"));
      }
      sizeLabel->setText(QStringLiteral("Download: %1 (%2) · stored locally in %3")
                             .arg(formatAudioBytes(totalDownload),
                                  parts.join(QStringLiteral(" · ")),
                                  audioDataDir()));
    }

    if (allInstalled && !downloading) {
      accept->setText(QStringLiteral("Save settings"));
      accept->setEnabled(true);
      statusLabel->setText(
          selectedPacks.size() > 1
              ? QStringLiteral("Installed — TinyASR will combine all %1 packs with automatic language detection.")
                    .arg(selectedPacks.size())
              : QStringLiteral("Installed — TinyASR is ready for offline dictation."));
      statusLabel->show();
    } else if (downloading) {
      accept->setText(QStringLiteral("Downloading… %1%").arg(qRound(downloadProgress * 100.0)));
      accept->setEnabled(false);
      statusLabel->setText(QStringLiteral("Download in progress — close this dialog to let it continue."));
      statusLabel->show();
    } else {
      accept->setText(missingPacks.size() > 1
                          ? QStringLiteral("Download & install (%1 packs)").arg(missingPacks.size())
                          : QStringLiteral("Download & install"));
      accept->setEnabled(true);
      statusLabel->hide();
    }
  };
  QObject::connect(packList, &QListWidget::itemChanged, content,
                   [&refreshModelInfo](QListWidgetItem *) { refreshModelInfo(); });
  QObject::connect(packSearch, &QLineEdit::textChanged, content, [packList](const QString &text) {
    const QString needle = text.trimmed().toLower();
    for (int i = 0; i < packList->count(); ++i) {
      QListWidgetItem *item = packList->item(i);
      if (!item) continue;
      const bool match = needle.isEmpty()
          || item->data(Qt::UserRole + 1).toString().contains(needle);
      item->setHidden(!match);
    }
  });
  refreshModelInfo();
  if (downloading) {
    accept->setEnabled(false);
    accept->setText(QStringLiteral("Downloading… %1%").arg(qRound(downloadProgress * 100.0)));
    statusLabel->setText(QStringLiteral("Download in progress — close this dialog to let it continue."));
    statusLabel->show();
  } else if (installed && missingTinyAsrPackIds(initialPacks).isEmpty()) {
    accept->setText(QStringLiteral("Save settings"));
  }
  dialog->setContentWidget(content);

  QObject::connect(cancel, &QAbstractButton::clicked, dialog, [dialog] {
    dialog->setProperty("audioAccepted", false);
    dialog->setOpen(false);
  });
  QObject::connect(accept, &QAbstractButton::clicked, dialog,
                   [dialog, checkedPackIds, languageCombo, &selectedMode] {
                     const QStringList selected = checkedPackIds();
                     if (selected.isEmpty()) return;
                     dialog->setProperty("audioAccepted", true);
                     dialog->setProperty("audioPacks", selected);
                     dialog->setProperty("audioPack", selected.first());
                     dialog->setProperty("audioLanguage", languageCombo->currentData().toString());
                     dialog->setProperty("audioMode", computeModeKey(selectedMode));
                     dialog->setOpen(false);
                   });

  QEventLoop loop;
  QObject::connect(dialog, &GlassDialog::openChanged, &loop, [&loop](bool open) {
    if (!open) QTimer::singleShot(170, &loop, &QEventLoop::quit);
  });
  QObject::connect(dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
  dialog->setOpen(true);
  loop.exec();
  result->accepted = dialog->property("audioAccepted").toBool();
  if (result->accepted) {
    const QStringList packs = normalizeAudioPackIds(dialog->property("audioPacks").toStringList(),
                                                      dialog->property("audioPack").toString());
    result->preferences.packIds = packs;
    result->preferences.packId = packs.isEmpty() ? dialog->property("audioPack").toString() : packs.first();
    result->preferences.language = dialog->property("audioLanguage").toString();
    result->preferences.computeMode = dialog->property("audioMode").toString();
    result->preferences.accepted = true;
  }
  dialog->deleteLater();
  return result->accepted;
}

} // namespace lazycoder::audio

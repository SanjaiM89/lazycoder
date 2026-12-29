#include "ui/widgets.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"

#include "core/hig.h"
#include "ui/glasspaint.h"

#include "ui/icons.h"

#include <QDateTime>
#include <QEasingCurve>
#include <QLineEdit>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QGraphicsOpacityEffect>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QScreen>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QVBoxLayout>

namespace lazycoder {

const Theme &theme() { return ThemeManager::instance().theme(); }


void paintHIGFocusRing(QPainter &painter, const QRectF &bounds, qreal radius)
{
  painter.save();
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(themeFocusRing(theme()), 2));
  painter.drawRoundedRect(bounds.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
  painter.restore();
}

bool isKeyboardFocusReason(Qt::FocusReason reason)
{
  return reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason
      || reason == Qt::ShortcutFocusReason;
}

namespace metrics {
int chatContentWidth(int viewportWidth, int preference)
{
  const int available = qMax(0, viewportWidth);
  const int maxWidth = qMax(chatContentMin, available - chatEdgeBudget);
  if (preference > 0) return qBound(chatContentMin, preference, maxWidth);
  return qBound(chatContentMin, int(available * 0.64), chatContentMax);
}

int automaticUiScale(int logicalWidth, int logicalHeight)
{
  if (logicalWidth <= 0) return 100;
  // Reference layout: 1500x850 logical pixels read well at 100%. Wider or
  // taller screens zoom up to 150%, smaller ones stay at 100%. Logical pixels
  // already include the system scale factor, so the result builds on it.
  // Rounded to 10% to match the settings choices.
  const int byWidth = int(100.0 * logicalWidth / 1500.0 + 0.5);
  const int byHeight = logicalHeight > 0 ? int(100.0 * logicalHeight / 850.0 + 0.5) : byWidth;
  return qBound(100, qMin(byWidth, byHeight) / 10 * 10, 150);
}

int automaticUiScaleForScreen(const QScreen *screen)
{
  if (!screen) return 100;
  const QRect logical = screen->availableGeometry();
  return automaticUiScale(logical.width(), logical.height());
}
} // namespace metrics

void repaintOnThemeChange(QWidget *widget)
{
  QObject::connect(&ThemeManager::instance(), &ThemeManager::changed, widget,
                   qOverload<>(&QWidget::update));
}

void applySearchFieldStyle(QLineEdit *field)
{
  if (!field) return;
  field->setAttribute(Qt::WA_Hover);
  const auto apply = [field] {
    const Theme &t = theme();
    const bool glass = backdrop::active();
    const auto rgba = [](const QColor &c, qreal alpha) {
      return QStringLiteral("rgba(%1,%2,%3,%4)")
          .arg(c.red()).arg(c.green()).arg(c.blue())
          .arg(qRound(c.alphaF() * alpha * 255.0));
    };
    const QString base = glass ? QStringLiteral("rgba(255,255,255,18)")
                               : (t.dark ? QColor(255, 255, 255, 12).name(QColor::HexArgb)
                                         : QStringLiteral("rgba(0,0,0,10)"));
    const QString focusBase = glass ? QStringLiteral("rgba(255,255,255,26)")
                                    : (t.dark ? QColor(255, 255, 255, 22).name(QColor::HexArgb)
                                              : QStringLiteral("rgba(0,0,0,16)"));
    const QString rim = glass ? QStringLiteral("rgba(255,255,255,34)") : rgba(t.border, 1.0);
    const QString rimHover = glass ? QStringLiteral("rgba(255,255,255,64)") : rgba(t.borderStrong, 1.0);
    const QString accent = t.violet.name(QColor::HexRgb);
    const QString accentSoft = QColor(t.violet.red(), t.violet.green(), t.violet.blue(), 90).name(QColor::HexArgb);
    field->setStyleSheet(QStringLiteral(
        "QLineEdit{background:%1;color:%2;border:1px solid %3;border-radius:9px;"
        "padding:5px 10px;selection-background-color:%4;selection-color:%5;}"
        "QLineEdit:hover{border-color:%6;}"
        "QLineEdit:focus{border-color:%7;background:%8;}")
        .arg(base, t.textPrimary.name(QColor::HexArgb), rim, accentSoft,
             t.selectionFg.name(QColor::HexArgb), rimHover, accent, focusBase));
    QPalette palette = field->palette();
    palette.setColor(QPalette::Base, Qt::transparent);
    palette.setColor(QPalette::Text, t.textPrimary);
    palette.setColor(QPalette::PlaceholderText, t.textMuted);
    field->setPalette(palette);
  };
  apply();
  QObject::connect(&ThemeManager::instance(), &ThemeManager::changed, field, apply);
}

// Hover wash via stylesheet (property-scoped so children are unaffected).
// The stylesheet is rebuilt on theme change so the wash colour tracks the
// active palette without every row class painting its own hover state.
void applyHoverWash(QWidget *widget, int radius)
{
  if (!widget) return;
  widget->setAttribute(Qt::WA_Hover);
  widget->setProperty("hoverWash", true);
  const auto apply = [widget, radius] {
    const QColor wash = theme().bgHover;
    widget->setStyleSheet(QStringLiteral(
        "QWidget[hoverWash=\"true\"] { border-radius: %1px; }"
        "QWidget[hoverWash=\"true\"]:hover { background-color: rgba(%2,%3,%4,%5); }")
        .arg(radius)
        .arg(wash.red()).arg(wash.green()).arg(wash.blue())
        .arg(qRound(wash.alphaF() * 255.0)));
  };
  apply();
  QObject::connect(&ThemeManager::instance(), &ThemeManager::changed, widget, apply);
}

// --------------------------------------------------------------- IconChip
IconChip::IconChip(const QString &iconName, ChipTone tone, int size, QWidget *parent)
    : QWidget(parent), icon_(iconName), tone_(tone), chipSize_(size)
{
  setFixedSize(chipSize_, chipSize_);
  setAttribute(Qt::WA_TransparentForMouseEvents);
  repaintOnThemeChange(this);
}

void IconChip::setIconName(const QString &name)
{
  icon_ = name;
  update();
}

void IconChip::setTone(ChipTone tone)
{
  tone_ = tone;
  update();
}

void IconChip::setChipSize(int pixels)
{
  chipSize_ = pixels;
  setFixedSize(chipSize_, chipSize_);
  update();
}

void IconChip::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  QColor fg = t.textTertiary;
  QColor bg = t.dark ? t.alpha(t.fillSecondary, 0.55) : t.bgMuted;
  QColor border = t.borderTertiary;
  switch (tone_) {
    case ChipTone::Primary: fg = t.accent; bg = t.alpha(t.primary, 0.16); border = t.alpha(t.primary, 0.30); break;
    case ChipTone::Success: fg = t.success; bg = t.alpha(t.success, 0.15); border = t.alpha(t.success, 0.30); break;
    case ChipTone::Warning: fg = t.warning; bg = t.alpha(t.warning, 0.15); border = t.alpha(t.warning, 0.35); break;
    case ChipTone::Danger: fg = t.danger; bg = t.alpha(t.danger, 0.14); border = t.alpha(t.danger, 0.35); break;
    case ChipTone::Info: fg = t.info; bg = t.alpha(t.info, 0.14); border = t.alpha(t.info, 0.30); break;
    case ChipTone::Muted: break;
  }
  const QRectF bounds = rect().adjusted(0.5, 0.5, -0.5, -0.5);
  const int radius = qMax(4, chipSize_ * 7 / 24);
  const bool glass = backdrop::surface(this, painter, bounds, radius,
                                       backdrop::Level::Control);
  painter.setPen(QPen(border, 1));
  painter.setBrush(glass ? QBrush(Qt::NoBrush) : QBrush(bg));
  painter.drawRoundedRect(bounds, radius, radius);
  const qreal iconSize = qMax(10.0, chipSize_ * 0.58);
  paintIcon(painter, icon_, QRectF((width() - iconSize) / 2.0, (height() - iconSize) / 2.0,
                                    iconSize, iconSize),
            fg, 1.9);
}

void fadeIn(QWidget *widget, int durationMs, int delayMs)
{
  if (!widget || !uiAnimationsEnabled()) return;
  auto *effect = new QGraphicsOpacityEffect(widget);
  effect->setOpacity(0.0);
  widget->setGraphicsEffect(effect);
  auto *animation = new QPropertyAnimation(effect, "opacity", widget);
  animation->setDuration(durationMs);
  animation->setStartValue(0.0);
  animation->setEndValue(1.0);
  animation->setEasingCurve(QEasingCurve::OutCubic);
  QObject::connect(animation, &QPropertyAnimation::finished, widget, [widget] {
    if (widget) widget->setGraphicsEffect(nullptr);
  });
  if (delayMs > 0) QTimer::singleShot(delayMs, widget, [animation] { animation->start(QAbstractAnimation::DeleteWhenStopped); });
  else animation->start(QAbstractAnimation::DeleteWhenStopped);
}

QString relativeTime(qint64 epochMs)
{
  if (epochMs <= 0) return QStringLiteral("now");
  const qint64 delta = QDateTime::currentMSecsSinceEpoch() - epochMs;
  if (delta < 60 * 1000) return QStringLiteral("just now");
  if (delta < 60 * 60 * 1000) return QStringLiteral("%1m ago").arg(delta / (60 * 1000));
  if (delta < 24 * 60 * 60 * 1000LL) return QStringLiteral("%1h ago").arg(delta / (60 * 60 * 1000));
  if (delta < 7 * 24 * 60 * 60 * 1000LL) return QStringLiteral("%1d ago").arg(delta / (24 * 60 * 60 * 1000));
  return QDateTime::fromMSecsSinceEpoch(epochMs).toString(QStringLiteral("MMM d"));
}

// ------------------------------------------------------------- IconButton
IconButton::IconButton(const QString &iconName, int iconSize, QWidget *parent)
    : QAbstractButton(parent), icon_(iconName), iconSize_(iconSize)
{
  setCursor(Qt::PointingHandCursor);
  setFocusPolicy(Qt::StrongFocus);
  setAttribute(Qt::WA_Hover);
  setAccessibleName(QString(iconName).replace(QLatin1Char('-'), QLatin1Char(' '))
                        .replace(QLatin1Char('_'), QLatin1Char(' ')));
  repaintOnThemeChange(this);
}

void IconButton::setIconName(const QString &name)
{
  icon_ = name;
  update();
}

void IconButton::setIconSize(int pixels)
{
  iconSize_ = pixels;
  updateGeometry();
  update();
}

void IconButton::setTone(Tone tone)
{
  tone_ = tone;
  update();
}

void IconButton::setActive(bool active)
{
  active_ = active;
  update();
}

QSize IconButton::sizeHint() const
{
  // HIG: keep every clickable control at or above the pointer-target floor.
  const int side = qMax(iconSize_ + 12, hig::control::comfortableTarget);
  return QSize(side, side);
}

void IconButton::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const QRectF bounds = rect().adjusted(1, 1, -1, -1);
  const bool dockItem = property("dockItem").toBool();
  if (active_ || hovered_ || isDown()) {
    const bool glass = backdrop::surface(this, painter, bounds, radius_,
                                         backdrop::Level::Control);
    if (!glass) {
      QColor wash = t.bgHover;
      if (active_) wash = dockItem ? t.violetSoft : (t.dark ? t.fillSecondary : t.bgActive);
      else if (isDown()) wash = t.bgActive;
      painter.setPen(Qt::NoPen);
      painter.setBrush(wash);
      painter.drawRoundedRect(bounds, radius_, radius_);
    }
  }
  QColor color = active_ ? (dockItem ? t.violetHover : t.textPrimary) : t.textTertiary;
  if (tone_ == Tone::Muted) color = t.textTertiary;
  else if (tone_ == Tone::Primary) color = t.primary;
  else if (tone_ == Tone::Danger) color = t.danger;
  if (hovered_ && tone_ == Tone::Normal) color = t.textPrimary;
  if (!isEnabled()) color.setAlphaF(0.35);
  const qreal size = qMin(iconSize_, qMin(width(), height()) - 4);
  if (!customPixmap_.isNull()) {
    const qreal logical = qMin(size, customPixmap_.width() / customPixmap_.devicePixelRatioF());
    if (!isEnabled()) painter.setOpacity(0.35);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawPixmap(QRectF((width() - logical) / 2, (height() - logical) / 2, logical, logical),
                       customPixmap_, QRectF(customPixmap_.rect()));
    painter.setOpacity(1.0);
    if (keyboardFocus_ && isEnabled()) paintHIGFocusRing(painter, bounds, radius_);
    return;
  }
  paintIcon(painter, icon_, QRectF((width() - size) / 2, (height() - size) / 2, size, size), color);
  if (keyboardFocus_ && isEnabled()) paintHIGFocusRing(painter, bounds, radius_);
}

void IconButton::enterEvent(QEnterEvent *) { hovered_ = true; update(); }
void IconButton::leaveEvent(QEvent *) { hovered_ = false; update(); }

void IconButton::focusInEvent(QFocusEvent *event)
{
  QAbstractButton::focusInEvent(event);
  keyboardFocus_ = isKeyboardFocusReason(event->reason());
  update();
}

void IconButton::focusOutEvent(QFocusEvent *event)
{
  QAbstractButton::focusOutEvent(event);
  keyboardFocus_ = false;
  update();
}

// ------------------------------------------------------------- PillButton
PillButton::PillButton(const QString &text, const QString &iconName, QWidget *parent)
    : QAbstractButton(parent), text_(text), icon_(iconName)
{
  setCursor(Qt::PointingHandCursor);
  setFocusPolicy(Qt::StrongFocus);
  setAttribute(Qt::WA_Hover);
  setAccessibleName(text);
  repaintOnThemeChange(this);
}

void PillButton::setText(const QString &text)
{
  text_ = text;
  updateGeometry();
  update();
}

void PillButton::setIconName(const QString &name)
{
  icon_ = name;
  update();
}

void PillButton::setCheckedLook(bool checked)
{
  checkedLook_ = checked;
  update();
}

QSize PillButton::sizeHint() const
{
  const QFontMetrics metrics(uiFont(11, QFont::Medium));
  int width = metrics.horizontalAdvance(text_) + 16;
  if (!icon_.isEmpty()) width += 16;
  return QSize(width, qMax(26, hig::control::minTarget));
}

void PillButton::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const QRectF bounds = rect().adjusted(0.5, 0.5, -0.5, -0.5);
  const bool glass = backdrop::surface(this, painter, bounds, 7,
                                       backdrop::Level::Control);
  painter.setPen(QPen(checkedLook_ ? t.border : t.borderTertiary, 1));
  painter.setBrush(glass ? QBrush(Qt::NoBrush)
                         : QBrush(checkedLook_ ? t.bgHover
                                               : (hovered_ ? t.bgHover : Qt::transparent)));
  painter.drawRoundedRect(bounds, 7, 7);

  qreal x = 8;
  const QColor color = checkedLook_ ? t.textPrimary : t.textSecondary;
  if (!icon_.isEmpty()) {
    paintIcon(painter, icon_, QRectF(x, (height() - 13) / 2.0, 13, 13), color);
    x += 16;
  }
  painter.setPen(color);
  painter.setFont(uiFont(11, QFont::Medium));
  painter.drawText(QRectF(x, 0, width() - x - 8, height()), Qt::AlignVCenter | Qt::AlignLeft, text_);
  if (keyboardFocus_ && isEnabled()) paintHIGFocusRing(painter, bounds, 7);
}

void PillButton::enterEvent(QEnterEvent *) { hovered_ = true; update(); }
void PillButton::leaveEvent(QEvent *) { hovered_ = false; update(); }

void PillButton::focusInEvent(QFocusEvent *event)
{
  QAbstractButton::focusInEvent(event);
  keyboardFocus_ = isKeyboardFocusReason(event->reason());
  update();
}

void PillButton::focusOutEvent(QFocusEvent *event)
{
  QAbstractButton::focusOutEvent(event);
  keyboardFocus_ = false;
  update();
}

// ----------------------------------------------------------------- Avatar
Avatar::Avatar(const QString &initial, int diameter, QWidget *parent)
    : QWidget(parent), initial_(initial), diameter_(diameter)
{
  setFixedSize(diameter, diameter);
  repaintOnThemeChange(this);
}

void Avatar::setInitial(const QString &initial)
{
  initial_ = initial;
  update();
}

void Avatar::setPixmap(const QPixmap &pixmap)
{
  pixmap_ = pixmap;
  scaledCache_ = QPixmap();
  scaledKey_ = 0;
  update();
}

void Avatar::setDiameter(int diameter)
{
  diameter_ = diameter;
  setFixedSize(diameter, diameter);
  update();
}

void Avatar::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  if (!pixmap_.isNull()) {
    QPainterPath clip;
    clip.addEllipse(rect());
    painter.setClipPath(clip);
    const QSize target = size() * qMax(1, int(devicePixelRatioF()));
    const qint64 key = pixmap_.cacheKey();
    if (scaledCache_.isNull() || scaledKey_ != key || scaledTarget_ != target) {
      scaledCache_ = pixmap_.scaled(target, Qt::KeepAspectRatioByExpanding,
                                     Qt::SmoothTransformation);
      scaledKey_ = key;
      scaledTarget_ = target;
    }
    const QPixmap &scaled = scaledCache_;
    const int x = (scaled.width() - target.width()) / 2;
    const int y = (scaled.height() - target.height()) / 2;
    painter.drawPixmap(QRectF(x / devicePixelRatioF(), y / devicePixelRatioF(),
                              target.width() / devicePixelRatioF(),
                              target.height() / devicePixelRatioF()),
                       scaled, QRectF(x, y, target.width(), target.height()));
    return;
  }
  painter.setPen(Qt::NoPen);
  painter.setBrush(t.primary);
  painter.drawEllipse(rect());
  painter.setPen(t.primaryFg);
  painter.setFont(uiFont(qMax(8, diameter_ * 2 / 5), QFont::DemiBold));
  painter.drawText(rect(), Qt::AlignCenter, initial_.left(1).toUpper());
}

// ---------------------------------------------------------------- Spinner
Spinner::Spinner(Size size, QWidget *parent)
    : QWidget(parent)
    , size_(size)
{
  setAttribute(Qt::WA_TranslucentBackground);
  setFocusPolicy(Qt::NoFocus);
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  setFixedSize(sizeHint());
  timer_.setInterval(kIntervalMs);
  timer_.setTimerType(Qt::CoarseTimer);
  connect(&timer_, &QTimer::timeout, this, [this] {
    step_ = (step_ + 1) % kSpokes;
    update();
  });
  repaintOnThemeChange(this);
}

void Spinner::setSpinnerSize(Size size)
{
  if (size_ == size)
    return;
  size_ = size;
  setFixedSize(sizeHint());
  updateGeometry();
  update();
}

void Spinner::setColor(const QColor &color)
{
  color_ = color;
  update();
}

void Spinner::start()
{
  spinning_ = true;
  if (isVisible() && !timer_.isActive())
    timer_.start();
  show();
}

void Spinner::stop()
{
  spinning_ = false;
  timer_.stop();
  update();
}

QSize Spinner::sizeHint() const
{
  const int s = static_cast<int>(size_);
  return {s, s};
}

void Spinner::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  if (spinning_ && !timer_.isActive())
    timer_.start();
}

void Spinner::hideEvent(QHideEvent *event)
{
  // Don't burn wakeups spinning while hidden (e.g. in a closed
  // popover/settings page); showEvent resumes the same animation phase.
  timer_.stop();
  QWidget::hideEvent(event);
}

void Spinner::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const qreal s = static_cast<qreal>(static_cast<int>(size_));
  const qreal spokeWidth = thickness_ > 0 ? thickness_ : qMax<qreal>(1.5, s * 0.1);
  const qreal outer = s / 2.0 - spokeWidth / 2.0; // keep round caps inside the widget
  const qreal inner = s * 0.24;
  const QColor base = color_.isValid() ? color_ : palette().color(QPalette::WindowText);
  painter.translate(width() / 2.0, height() / 2.0);
  for (int i = 0; i < kSpokes; ++i) {
    const int age = (step_ - i + kSpokes) % kSpokes;
    const qreal t = 1.0 - static_cast<qreal>(age) / kSpokes;
    const qreal opacity = kTrailFloor + (1.0 - kTrailFloor) * t * t;
    QColor c = base;
    c.setAlphaF(base.alphaF() * opacity);
    painter.setPen(QPen(c, spokeWidth, Qt::SolidLine, Qt::RoundCap));
    painter.save();
    painter.rotate(i * (360.0 / kSpokes)); // clockwise from 12 o'clock
    painter.drawLine(QPointF(0, -inner), QPointF(0, -outer));
    painter.restore();
  }
}

// --------------------------------------------------- GlassSegmentedControl
GlassSegmentedControl::GlassSegmentedControl(const QStringList &labels, int heightPx, QWidget *parent)
    : QWidget(parent), labels_(labels), heightPx_(heightPx)
{
  setCursor(Qt::PointingHandCursor);
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setFixedHeight(heightPx_);
  repaintOnThemeChange(this);
  thumbAnim_ = new QVariantAnimation(this);
  thumbAnim_->setDuration(240);
  QEasingCurve spring(QEasingCurve::OutBack);
  spring.setOvershoot(1.25);
  thumbAnim_->setEasingCurve(spring);
  thumbAnim_->setStartValue(0.0);
  thumbAnim_->setEndValue(1.0);
  connect(thumbAnim_, &QVariantAnimation::valueChanged, this,
          [this](const QVariant &value) {
            thumbT_ = value.toReal();
            update();
          });
  liftAnim_ = new QVariantAnimation(this);
  liftAnim_->setDuration(150);
  liftAnim_->setEasingCurve(QEasingCurve::OutCubic);
  connect(liftAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
    lift_ = value.toReal();
    update();
  });
}

QVector<int> GlassSegmentedControl::preferredWidths() const
{
  QVector<int> widths;
  const QFontMetrics metrics(uiFont(11));
  for (const QString &label : labels_)
    widths.append(metrics.horizontalAdvance(label) + 18);
  return widths;
}

QSize GlassSegmentedControl::sizeHint() const
{
  int total = 4;
  for (int w : preferredWidths())
    total += w;
  return QSize(total, heightPx_);
}

QSize GlassSegmentedControl::minimumSizeHint() const
{
  return sizeHint();
}

QRectF GlassSegmentedControl::itemRect(int index) const
{
  const QVector<int> widths = preferredWidths();
  int total = 0;
  for (int w : widths)
    total += w;
  const qreal innerW = qMax(0, width() - 4);
  const qreal scale = total > 0 ? innerW / total : 0;
  qreal x = 2;
  for (int i = 0; i < index && i < widths.size(); ++i)
    x += widths[i] * scale;
  const qreal w = index < widths.size() ? widths[index] * scale : 0;
  return QRectF(x, 2, w, qMax(0, height() - 4));
}

QRectF GlassSegmentedControl::thumbRect() const
{
  if (thumbTo_.isEmpty())
    return itemRect(current_);
  const qreal t = thumbT_;
  return QRectF(thumbFrom_.x() + (thumbTo_.x() - thumbFrom_.x()) * t,
                thumbFrom_.y() + (thumbTo_.y() - thumbFrom_.y()) * t,
                thumbFrom_.width() + (thumbTo_.width() - thumbFrom_.width()) * t,
                thumbFrom_.height() + (thumbTo_.height() - thumbFrom_.height()) * t);
}

int GlassSegmentedControl::nearestIndex(qreal x) const
{
  int best = 0;
  qreal bestDist = 1e18;
  for (int i = 0; i < labels_.size(); ++i) {
    const qreal center = itemRect(i).center().x();
    const qreal dist = qAbs(center - x);
    if (dist < bestDist) {
      bestDist = dist;
      best = i;
    }
  }
  return best;
}

void GlassSegmentedControl::animateThumbTo(const QRectF &target)
{
  thumbFrom_ = thumbRect();
  thumbTo_ = target;
  thumbAnim_->stop();
  thumbAnim_->setStartValue(0.0);
  thumbAnim_->setEndValue(1.0);
  thumbT_ = 0;
  thumbAnim_->start();
}

void GlassSegmentedControl::animateLiftTo(qreal target)
{
  liftAnim_->stop();
  liftAnim_->setStartValue(lift_);
  liftAnim_->setEndValue(target);
  liftAnim_->start();
}

void GlassSegmentedControl::selectIndex(int index, bool animate, bool user)
{
  if (labels_.isEmpty())
    return;
  index = qBound(0, index, int(labels_.size()) - 1);
  const bool changed = index != current_;
  current_ = index;
  if (animate) {
    animateThumbTo(itemRect(index));
  } else {
    thumbAnim_->stop();
    thumbFrom_ = thumbTo_ = itemRect(index);
    thumbT_ = 1;
  }
  update();
  if (user && changed)
    emit currentIndexChanged(index);
}

void GlassSegmentedControl::setCurrentIndex(int index, bool animate)
{
  selectIndex(index, animate, false);
}

void GlassSegmentedControl::followPointer(qreal x)
{
  const int idx = preview_ >= 0 ? preview_ : current_;
  const qreal w = itemRect(idx).width();
  const qreal nx = qBound<qreal>(2, x - w / 2, qMax<qreal>(2, width() - 2 - w));
  thumbFrom_ = thumbTo_ = QRectF(nx, 2, w, qMax(0, height() - 4));
  thumbT_ = 1;
  preview_ = nearestIndex(x);
}

void GlassSegmentedControl::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  if (labels_.isEmpty())
    return;
  const qreal radius = height() / 2.0;
  const QRectF track = rect().adjusted(0.5, 0.5, -0.5, -0.5);
  const bool glass = backdrop::surface(this, painter, track, radius,
                                       backdrop::Level::Control);
  painter.setPen(QPen(t.alpha(t.borderTertiary, 0.8), 1));
  painter.setBrush(glass ? QBrush(Qt::NoBrush) : QBrush(t.bgSubtle));
  painter.drawRoundedRect(track, radius, radius);

  const QRectF base = thumbRect();
  const QRectF grown = base.adjusted(-6 * lift_, -3.5 * lift_, 6 * lift_, 3.5 * lift_);
  if (isEnabled() && glass) {
    backdrop::surface(this, painter, grown, grown.height() / 2,
                      backdrop::Level::Card);
  } else if (isEnabled()) {
    glass::paintGlass(painter, grown, grown.height() / 2, QPixmap(), QPointF(), t.dark,
                      6 + int(6 * lift_));
  } else {
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.alpha(t.fillSecondary, 0.6));
    painter.drawRoundedRect(grown, grown.height() / 2, grown.height() / 2);
  }

  const int active = preview_ >= 0 ? preview_ : current_;
  for (int i = 0; i < labels_.size(); ++i) {
    const bool selected = i == active;
    painter.setFont(uiFont(11, selected ? QFont::Medium : QFont::Normal));
    painter.setPen(!isEnabled() ? t.textMuted
                                : selected ? t.textPrimary
                                           : t.textSecondary);
    painter.drawText(itemRect(i), Qt::AlignCenter, labels_[i]);
  }
  if (keyboardFocus_ && isEnabled()) {
    painter.setPen(QPen(t.alpha(t.accent, 0.55), 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(rect().adjusted(1.5, 1.5, -1.5, -1.5), radius, radius);
  }
}

void GlassSegmentedControl::mousePressEvent(QMouseEvent *event)
{
  if (!isEnabled() || event->button() != Qt::LeftButton || labels_.isEmpty()) {
    QWidget::mousePressEvent(event);
    return;
  }
  pressed_ = true;
  preview_ = nearestIndex(event->position().x());
  followPointer(event->position().x());
  animateLiftTo(1.0);
  setFocus(Qt::MouseFocusReason);
  event->accept();
}

void GlassSegmentedControl::mouseMoveEvent(QMouseEvent *event)
{
  QWidget::mouseMoveEvent(event);
  if (pressed_) {
    followPointer(event->position().x());
    update();
    return;
  }
  const bool hovering = rect().contains(event->position().toPoint());
  if (hovering != hovering_) {
    hovering_ = hovering;
    animateLiftTo(hovering ? 0.18 : 0.0);
  }
}

void GlassSegmentedControl::mouseReleaseEvent(QMouseEvent *event)
{
  if (pressed_ && event->button() == Qt::LeftButton) {
    pressed_ = false;
    const int idx = preview_ >= 0 ? preview_ : current_;
    preview_ = -1;
    animateLiftTo(hovering_ ? 0.18 : 0.0);
    selectIndex(idx, true, true);
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

void GlassSegmentedControl::leaveEvent(QEvent *event)
{
  hovering_ = false;
  if (!pressed_)
    animateLiftTo(0.0);
  QWidget::leaveEvent(event);
}

void GlassSegmentedControl::keyPressEvent(QKeyEvent *event)
{
  if (!isEnabled()) {
    QWidget::keyPressEvent(event);
    return;
  }
  if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Up)
    selectIndex(current_ - 1, true, true);
  else if (event->key() == Qt::Key_Right || event->key() == Qt::Key_Down)
    selectIndex(current_ + 1, true, true);
  else {
    QWidget::keyPressEvent(event);
    return;
  }
  event->accept();
}

void GlassSegmentedControl::focusInEvent(QFocusEvent *event)
{
  QWidget::focusInEvent(event);
  keyboardFocus_ = isKeyboardFocusReason(event->reason());
  update();
}

void GlassSegmentedControl::focusOutEvent(QFocusEvent *event)
{
  QWidget::focusOutEvent(event);
  keyboardFocus_ = false;
  update();
}

void GlassSegmentedControl::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  thumbAnim_->stop();
  thumbFrom_ = thumbTo_ = itemRect(current_);
  thumbT_ = 1;
}

// -------------------------------------------------------------- ToastHost
class ToastHost::Toast : public QWidget {
  Q_OBJECT
signals:
  void closeRequested();
  void activated();
protected:
  void mousePressEvent(QMouseEvent*) override { emit activated(); }
public:
  Toast(QWidget *parent, const QString &message, ToastKind kind, const QString &title)
      : QWidget(parent), kind_(kind), title_(title)
  {
    // .toast: min(340px, 100vw-32px) wide, 9px padding, 3px kind accent bar,
    // 18px kind icon disc, optional title, wrapped message, close button.
    const int hostWidth = parentWidget() ? parentWidget()->width() : 0;
    const int fixedW = hostWidth > 0 ? qMin(340, qMax(160, hostWidth - 32)) : 340;
    setFixedWidth(fixedW);
    const int bodyWidth = fixedW - 65; // 10 pad + 18 disc + 8 gap + 20 close + 9 pad
    messageLines_ = wrapText(message, uiFont(11), qMax(40, bodyWidth));
    const QFontMetrics msgMetrics(uiFont(11));
    lineHeight_ = int(msgMetrics.height() * 1.17);
    const int titleHeight = title.isEmpty() ? 0 : QFontMetrics(uiFont(11, QFont::DemiBold)).height() + 1;
    const int bodyHeight = titleHeight + int(messageLines_.size()) * lineHeight_;
    setFixedHeight(18 + qMax(18, bodyHeight));

    auto *close = new IconButton(QStringLiteral("close"), 11, this);
    close->setFixedSize(24, 24);
    close->setRadius(5);
    close->setToolTip(QStringLiteral("Dismiss"));
    close->move(fixedW - 29, 9);
    connect(close, &QAbstractButton::clicked, this, [this] {
      emit closeRequested();
      fadeOut();
    });

    effect_ = new QGraphicsOpacityEffect(this);
    effect_->setOpacity(0.0);
    setGraphicsEffect(effect_);
  }

  void showAnimated()
  {
    if (!uiAnimationsEnabled()) {
      effect_->setOpacity(1.0);
      show();
      return;
    }
    show();
    if (!uiAnimationsEnabled()) { effect_->setOpacity(1.0); return; }
    auto *animation = new QPropertyAnimation(effect_, "opacity", this);
    animation->setDuration(220);
    animation->setStartValue(0.0);
    animation->setEndValue(1.0);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    animation->start(QAbstractAnimation::DeleteWhenStopped);
  }

  void fadeOut()
  {
    if (!uiAnimationsEnabled()) {
      deleteLater();
      return;
    }
    if (fading_) return;
    fading_ = true;
    if (!uiAnimationsEnabled()) { deleteLater(); return; }
    auto *animation = new QPropertyAnimation(effect_, "opacity", this);
    animation->setDuration(180);
    animation->setStartValue(effect_->opacity());
    animation->setEndValue(0.0);
    connect(animation, &QPropertyAnimation::finished, this, &QObject::deleteLater);
    animation->start(QAbstractAnimation::DeleteWhenStopped);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();

    QColor tone = t.info;
    QString glyph = QStringLiteral("info");
    if (kind_ == ToastKind::Success) { tone = t.success; glyph = QStringLiteral("check"); }
    if (kind_ == ToastKind::Error) { tone = t.danger; glyph = QStringLiteral("alert"); }
    if (kind_ == ToastKind::Warning) { tone = t.warning; glyph = QStringLiteral("alert"); }

    // Soft offset shadow approximating shadow-md, then the card itself.
    const QRectF cardBounds = rect().adjusted(0.5, 0.5, -0.5, -0.5);
    const bool glass = backdrop::surface(this, painter, cardBounds, 9,
                                         backdrop::Level::Popup);
    if (!glass) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor(0, 0, 0, 16));
      painter.drawRoundedRect(rect().adjusted(0, 3, 0, -3), 9, 9);
      painter.setPen(QPen(t.borderTertiary, 1));
      painter.setBrush(t.bgElevated);
      painter.drawRoundedRect(cardBounds, 9, 9);
    }

    // 3px left accent in the kind colour.
    painter.save();
    {
      QPainterPath clip;
      clip.addRoundedRect(QRectF(rect()), 9, 9);
      painter.setClipPath(clip);
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(tone);
    painter.drawRect(QRectF(0, 0, 3, height()));
    painter.restore();

    // 18px kind disc with soft fill.
    const QPointF discCenter(19, 18);
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.alpha(tone, 0.15));
    painter.drawEllipse(discCenter, 9, 9);
    paintIcon(painter, glyph, QRectF(discCenter.x() - 5.5, discCenter.y() - 5.5, 11, 11), tone);

    int y = 9;
    if (!title_.isEmpty()) {
      painter.setFont(uiFont(11, QFont::DemiBold));
      painter.setPen(t.textPrimary);
      painter.drawText(QRectF(36, y, width() - 65, lineHeight_), Qt::AlignLeft | Qt::AlignTop, title_);
      y += QFontMetrics(uiFont(11, QFont::DemiBold)).height() + 1;
    }
    painter.setFont(uiFont(11));
    painter.setPen(t.textSecondary);
    for (const QString &line : messageLines_) {
      painter.drawText(QRectF(36, y, width() - 65, lineHeight_), Qt::AlignLeft | Qt::AlignTop, line);
      y += lineHeight_;
    }
  }

private:
  // overflow-wrap: anywhere word wrap for the message body.
  static QStringList wrapText(const QString &text, const QFont &font, int maxWidth)
  {
    const QFontMetrics metrics(font);
    QStringList lines;
    for (const QString &paragraph : text.split(QLatin1Char('\n'))) {
      QString current;
      const auto flush = [&] {
        lines.append(current);
        current.clear();
      };
      for (QString word : paragraph.split(QLatin1Char(' '), Qt::KeepEmptyParts)) {
        while (metrics.horizontalAdvance(word) > maxWidth && !word.isEmpty()) {
          if (!current.isEmpty()) {
            flush();
            continue;
          }
          int take = 1;
          while (take < word.size() && metrics.horizontalAdvance(word.left(take + 1)) <= maxWidth) ++take;
          lines.append(word.left(take));
          word = word.mid(take);
        }
        if (word.isEmpty() && current.isEmpty()) continue;
        const QString candidate = current.isEmpty() ? word : current + QLatin1Char(' ') + word;
        if (metrics.horizontalAdvance(candidate) <= maxWidth || current.isEmpty()) {
          current = candidate;
        } else {
          flush();
          current = word;
        }
      }
      flush();
    }
    if (lines.isEmpty()) lines.append(QString());
    return lines;
  }

  ToastKind kind_;
  QString title_;
  QStringList messageLines_;
  int lineHeight_ = 15;
  bool fading_ = false;
  QGraphicsOpacityEffect *effect_ = nullptr;
};

// ------------------------------------------------------------ ToggleSwitch
ToggleSwitch::ToggleSwitch(QWidget *parent) : QAbstractButton(parent)
{
  setCheckable(true);
  setFixedSize(34, 20);
  setCursor(Qt::PointingHandCursor);
  setFocusPolicy(Qt::StrongFocus);
  setAttribute(Qt::WA_Hover);
  repaintOnThemeChange(this);
  anim_ = new QVariantAnimation(this);
  anim_->setDuration(140);
  anim_->setEasingCurve(QEasingCurve::OutCubic);
  connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
    knob_ = value.toReal();
    update();
  });
  connect(this, &QAbstractButton::toggled, this, [this](bool on) {
    if (!uiAnimationsEnabled() || !isVisible()) {
      anim_->stop();
      knob_ = on ? 1.0 : 0.0;
      update();
      return;
    }
    anim_->stop();
    anim_->setStartValue(knob_);
    anim_->setEndValue(on ? 1.0 : 0.0);
    anim_->start();
  });
}

void ToggleSwitch::setCheckedInstant(bool checked)
{
  anim_->stop();
  setChecked(checked);
  knob_ = checked ? 1.0 : 0.0;
  update();
}

void ToggleSwitch::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const QRectF track(0, 0, 34, 20);
  if (isChecked()) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(underMouse() ? t.violetHover : t.violet);
    painter.drawRoundedRect(track, 10, 10);
  } else if (!backdrop::surface(this, painter, track, 10, backdrop::Level::Control)) {
    painter.setPen(QPen(t.border, 1));
    painter.setBrush(underMouse() ? t.bgHover : t.bgSubtle);
    painter.drawRoundedRect(track.adjusted(0.5, 0.5, -0.5, -0.5), 9.5, 9.5);
  }
  painter.setPen(Qt::NoPen);
  painter.setBrush(isChecked() ? t.violetFg : t.textMuted);
  painter.drawEllipse(QRectF(3 + knob_ * 14, 3, 14, 14));
  if (keyboardFocus_ && hasFocus()) {
    painter.setPen(QPen(t.violetFocus, 1.5));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(0.75, 0.75, 32.5, 18.5), 9.5, 9.5);
  }
}

void ToggleSwitch::focusInEvent(QFocusEvent *event)
{
  QAbstractButton::focusInEvent(event);
  keyboardFocus_ = isKeyboardFocusReason(event->reason());
  update();
}

void ToggleSwitch::focusOutEvent(QFocusEvent *event)
{
  QAbstractButton::focusOutEvent(event);
  keyboardFocus_ = false;
  update();
}

void ToggleSwitch::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
    click();
    return;
  }
  QAbstractButton::keyPressEvent(event);
}

ToastHost::ToastHost(QWidget *parent) : QWidget(parent)
{
  setAttribute(Qt::WA_TransparentForMouseEvents);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(8);
  setLayout(layout);
}

void ToastHost::showToast(const QString &message, ToastKind kind, int timeoutMs, const QString &title)
{
  auto *layout = qobject_cast<QVBoxLayout *>(this->layout());
  if (!layout) return;
  if (activeToasts_.contains(message)) return;
  activeToasts_.insert(message);
  auto *toast = new Toast(this, message, kind, title);
  layout->addWidget(toast, 0, Qt::AlignRight);
  toast->showAnimated();
  connect(toast, &Toast::closeRequested, this, [this, message] {
    activeToasts_.remove(message);
    QTimer::singleShot(210, this, [this] { reposition(); });
  });
  connect(toast, &Toast::activated, this, [this, message] { emit toastClicked(message); });
  if (timeoutMs > 0) QTimer::singleShot(timeoutMs, toast, [toast] { toast->fadeOut(); });
  QTimer::singleShot(timeoutMs + 260, this, [this, message] { activeToasts_.remove(message); reposition(); });
  reposition();
}

void ToastHost::reposition()
{
  if (!parentWidget()) return;
  const QSize hint = sizeHint();
  setGeometry(parentWidget()->width() - hint.width() - margin_,
              margin_, hint.width(), hint.height());
  raise();
}

// --------------------------------------------------------- SlimScrollBar
SlimScrollBar::SlimScrollBar(Qt::Orientation orientation, QWidget *parent)
    : QScrollBar(orientation, parent)
{
  // Electron scrollbar: 10px track, thumb inset by a 3px transparent border.
  if (orientation == Qt::Horizontal) setFixedHeight(10);
  else setFixedWidth(10);
  repaintOnThemeChange(this);
}

void SlimScrollBar::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  QStyleOptionSlider option;
  initStyleOption(&option);
  const QRect handle = style()->subControlRect(QStyle::CC_ScrollBar, &option,
                                              QStyle::SC_ScrollBarSlider, this);
  if (handle.isEmpty()) return;
  const Theme &t = theme();
  QRectF bar = handle;
  if (orientation() == Qt::Horizontal) {
    bar.setHeight(4);
    bar.moveTop((height() - 4) / 2.0);
    bar.adjust(3, 0, -3, 0);
  } else {
    bar.setWidth(4);
    bar.moveLeft((width() - 4) / 2.0);
    bar.adjust(0, 3, 0, -3);
  }
  painter.setPen(Qt::NoPen);
  if (backdrop::active()) {
    QColor handleColor = backdrop::accent();
    handleColor.setAlpha(underMouse() ? 180 : 110);
    painter.setBrush(handleColor);
  } else {
    painter.setBrush(underMouse() ? t.borderStrong : t.scrollbar);
  }
  painter.drawRoundedRect(bar, 2, 2);
}

// -------------------------------------------------------------- ScrollArea
ScrollArea::ScrollArea(QWidget *parent) : QScrollArea(parent)
{
  setFrameShape(QFrame::NoFrame);
  setWidgetResizable(true);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  setBackgroundRole(true);
  smoothTimer_ = new QTimer(this);
  smoothTimer_->setInterval(16);
  connect(smoothTimer_, &QTimer::timeout, this, [this] {
    QScrollBar *bar = verticalScrollBar();
    if (!bar) { stopSmoothScroll(); return; }
    scrollTarget_ = qBound<qreal>(bar->minimum(), scrollTarget_, bar->maximum());
    const qreal diff = scrollTarget_ - scrollPos_;
    if (qAbs(diff) < 0.6) {
      scrollPos_ = scrollTarget_;
      lastWrittenValue_ = qRound(scrollPos_);
      bar->setValue(lastWrittenValue_);
      stopSmoothScroll();
      return;
    }
    scrollPos_ += diff * 0.24;
    lastWrittenValue_ = qRound(scrollPos_);
    bar->setValue(lastWrittenValue_);
  });
  connect(verticalScrollBar(), &QScrollBar::sliderPressed, this, [this] { stopSmoothScroll(); });
  connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
    if (smoothActive_ && value != lastWrittenValue_) stopSmoothScroll();
  });
  connect(&ThemeManager::instance(), &ThemeManager::changed, this,
          [this] { updateBackdrop(); });
}

void ScrollArea::stopSmoothScroll()
{
  smoothActive_ = false;
  lastWrittenValue_ = -1;
  if (smoothTimer_ && smoothTimer_->isActive()) smoothTimer_->stop();
}

void ScrollArea::wheelEvent(QWheelEvent *event)
{
  QScrollBar *bar = verticalScrollBar();
  if (!bar || !uiAnimationsEnabled() || (event->modifiers() & Qt::ControlModifier)) {
    QScrollArea::wheelEvent(event);
    return;
  }
  // High-precision touchpad pixel deltas pass through directly for 1:1 feel.
  if (event->pixelDelta().y() != 0 && event->source() != Qt::MouseEventNotSynthesized) {
    stopSmoothScroll();
    QScrollArea::wheelEvent(event);
    return;
  }
  const int dy = event->angleDelta().y();
  if (dy == 0) {
    QScrollArea::wheelEvent(event);
    return;
  }
  if (!smoothActive_) {
    scrollPos_ = bar->value();
    scrollTarget_ = bar->value();
    smoothActive_ = true;
  }
  const qreal step = -(dy / 120.0) * 104.0;
  scrollTarget_ = qBound<qreal>(bar->minimum(), scrollTarget_ + step, bar->maximum());
  if (!smoothTimer_->isActive()) smoothTimer_->start();
  event->accept();
}

void ScrollArea::setBackgroundRole(bool useSubtle)
{
  useSubtle_ = useSubtle;
  updateBackdrop();
}

void ScrollArea::updateBackdrop()
{
  QPalette pal = palette();
  if (backdrop::active()) {
    // Let the frosted surface behind the scroll area show through.
    pal.setColor(QPalette::Window, Qt::transparent);
    pal.setColor(QPalette::Base, Qt::transparent);
    setPalette(pal);
    viewport()->setPalette(pal);
    setAutoFillBackground(false);
    viewport()->setAutoFillBackground(false);
    return;
  }
  // The subtle tone belongs to the sidebar card and takes that card's own
  // colour (dark charcoal puts the card on the container tier).
  const Theme &t = theme();
  const QColor color = useSubtle_ ? (t.dark ? t.bgContainer : t.bgSubtle) : t.bgLayout;
  pal.setColor(QPalette::Window, color);
  pal.setColor(QPalette::Base, color);
  setPalette(pal);
  viewport()->setPalette(pal);
  setAutoFillBackground(true);
  viewport()->setAutoFillBackground(true);
}

} // namespace lazycoder

#include "widgets.moc"

#include "glasscontextmenu.h"

#include "core/theme.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QContextMenuEvent>
#include <QEasingCurve>
#include <QFontMetricsF>
#include <QGraphicsBlurEffect>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QTimer>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QtMath>

namespace lazycoder {

namespace {

constexpr int kShadow = 32;      // transparent margin around the glass for the shadow
constexpr int kBlurMargin = 24;  // extra backdrop captured so blur has no dark edges
constexpr qreal kRadius = 14;
constexpr qreal kPad = 6;        // inner padding of the glass
constexpr qreal kItemH = 28;
constexpr qreal kSepH = 9;
constexpr qreal kHPad = 10;      // horizontal padding inside an item
constexpr qreal kIcon = 16;
constexpr qreal kGap = 8;
constexpr qreal kMinW = 190;
constexpr qreal kPillRadius = 8;
constexpr qreal kHeaderH = 34;    // header row without sublabel
constexpr qreal kHeaderSubH = 48; // header row with sublabel (avatar + 2 lines)

// Gaussian-ish blur of a pixmap (done once, when the menu opens).
QPixmap blurPixmap(const QPixmap &src, qreal radius)
{
  QImage img = src.toImage();
  const qreal dpr = img.devicePixelRatio();
  img.setDevicePixelRatio(1);

  QGraphicsScene scene;
  auto *item = scene.addPixmap(QPixmap::fromImage(img));
  auto *fx = new QGraphicsBlurEffect;
  fx->setBlurRadius(radius * dpr);
  fx->setBlurHints(QGraphicsBlurEffect::QualityHint);
  item->setGraphicsEffect(fx);

  QImage out(img.size(), QImage::Format_ARGB32_Premultiplied);
  out.fill(Qt::transparent);
  QPainter p(&out);
  scene.render(&p, QRectF(out.rect()), QRectF(out.rect()));
  p.end();

  out.setDevicePixelRatio(dpr);
  return QPixmap::fromImage(out);
}

// Charcoal-light uses a light hover tint, so hot text must be dark;
// charcoal-dark (dark tint) and other themes keep white.
QColor hotTextColor(const Theme &t)
{
  if (t.hoverTint.isValid() && !t.dark)
    return t.textPrimary;
  return Qt::white;
}

} // namespace

// ---------------------------------------------------------------------------
// The glass popup itself
// ---------------------------------------------------------------------------
class GlassMenuPopup : public QWidget {
  Q_OBJECT
public:
  GlassMenuPopup(const QVector<GlassMenuItem> &items, const QString &name, QWidget *owner)
      : QWidget(owner, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint)
      , items_(items)
  {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(name);
    setFont(uiFont(12));

    // open / close animation (spring-ish overshoot on open)
    anim_ = new QVariantAnimation(this);
    connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
      progress_ = v.toReal();
      update();
    });
    connect(anim_, &QVariantAnimation::finished, this, [this] {
      if (closing_)
        hide();
    });

    // hover pill: slides between rows
    rectAnim_ = new QVariantAnimation(this);
    rectAnim_->setDuration(140);
    rectAnim_->setEasingCurve(QEasingCurve::OutCubic);
    connect(rectAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
      hoverRect_ = v.toRectF();
      update();
    });

    // hover pill: fades in / out
    fadeAnim_ = new QVariantAnimation(this);
    fadeAnim_->setDuration(120);
    fadeAnim_->setEasingCurve(QEasingCurve::OutCubic);
    connect(fadeAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
      hoverOpacity_ = v.toReal();
      update();
    });

    layoutItems();
  }

  // Show the menu with its top-left (or the nearest corner, when flipped) at `globalPos`.
  void popup(const QPoint &globalPos)
  {
    QScreen *scr = QGuiApplication::screenAt(globalPos);
    if (!scr)
      scr = QGuiApplication::primaryScreen();
    const QRect av = scr->availableGeometry();

    const int w = qCeil(body_.width());
    const int h = qCeil(body_.height());
    int x = globalPos.x();
    int y = globalPos.y();

    // flip to the other side of the cursor when it would overflow the screen
    const bool flipX = x + w > av.right() + 1;
    const bool flipY = y + h > av.bottom() + 1;
    if (flipX)
      x = globalPos.x() - w;
    if (flipY)
      y = globalPos.y() - h;
    // Keep the menu on screen without ever detaching it from the anchor: only
    // the edge away from the anchor may be clamped. (Clamping both edges, as
    // qBound did, could shove the menu far above the control it belongs to.)
    if (flipX)
      x = qMax(av.left(), x);
    else
      x = qMin(x, qMax(av.left(), av.right() + 1 - w));
    if (flipY)
      y = qMax(av.top(), y);
    else
      y = qMin(y, qMax(av.top(), av.bottom() + 1 - h));

    // the animation grows out of the corner nearest the cursor
    origin_ = QPointF(flipX ? w : 0, flipY ? h : 0);

    // Snapshot what's behind the menu and blur it (the "glass").
    // Wayland forbids screen grabs, so skip the attempt there and use the
    // tinted fallback. (Fails gracefully elsewhere -> tinted fallback.)
    if (QGuiApplication::platformName() != QStringLiteral("wayland")) {
      const QRect grab(x - kBlurMargin, y - kBlurMargin, w + 2 * kBlurMargin,
                       h + 2 * kBlurMargin);
      const QPixmap shot = scr->grabWindow(0, grab.x() - scr->geometry().x(),
                                           grab.y() - scr->geometry().y(), grab.width(),
                                           grab.height());
      if (!shot.isNull()) {
        backdrop_ = blurPixmap(shot, 14);
        hasBackdrop_ = true;
      }
    }

    setFixedSize(w + 2 * kShadow, h + 2 * kShadow);
    move(x - kShadow, y - kShadow);

    progress_ = 0;
    show();
    setFocus();

    QEasingCurve spring(QEasingCurve::OutBack);
    spring.setOvershoot(1.1);
    anim_->stop();
    anim_->setDuration(220);
    anim_->setEasingCurve(spring);
    anim_->setStartValue(0.0);
    anim_->setEndValue(1.0);
    anim_->start();
  }

  void dismiss()
  {
    if (closing_)
      return;
    closing_ = true;
    anim_->stop();
    anim_->setDuration(110);
    anim_->setEasingCurve(QEasingCurve::InCubic);
    anim_->setStartValue(progress_);
    anim_->setEndValue(0.0);
    anim_->start();
  }

  // Keep the menu tied to the control it opened from: if that control or its
  // window moves, resizes or hides while the menu is open, dismiss instead of
  // leaving the menu floating at a stale position (native menus do the same).
  void followAnchor(QWidget *anchor)
  {
    anchor_ = anchor;
    if (!anchor_)
      return;
    anchor_->installEventFilter(this);
    if (QWidget *win = anchor_->window())
      win->installEventFilter(this);
  }

signals:
  void closed();

protected:
  // -- painting ----------------------------------------------------------
  void paintEvent(QPaintEvent *) override
  {
    const Theme &t = theme();
    const bool dark = t.dark;
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                     QPainter::SmoothPixmapTransform);

    // open/close transform: scale + fade around the corner nearest the cursor
    p.setOpacity(qBound(0.0, progress_ * 2.2, 1.0));
    p.translate(kShadow, kShadow);
    p.translate(origin_);
    p.scale(scaleNow(), scaleNow());
    p.translate(-origin_);

    const QRectF body(0, 0, body_.width(), body_.height());
    QPainterPath path;
    path.addRoundedRect(body, kRadius, kRadius);

    // soft layered shadow
    p.setPen(Qt::NoPen);
    for (int i = 14; i >= 1; --i) {
      p.setBrush(QColor(0, 0, 0, dark ? 7 : 4));
      p.drawRoundedRect(body.adjusted(-i, -i + 8, i, i + 8), kRadius + i, kRadius + i);
    }

    // custom appearance: frosted slice of the window wallpaper, aligned to
    // the menu's real position (bypassing the open/close transform).
    bool customGlass = false;
    {
      p.save();
      p.resetTransform();
      customGlass = backdrop::surface(
          this, p, QRectF(kShadow, kShadow, body_.width(), body_.height()), 10, backdrop::Level::Popup);
      p.restore();
    }

    if (!customGlass) {
      // the glass: blurred backdrop + theme tint + top sheen
      p.save();
      p.setClipPath(path);
      if (hasBackdrop_)
        p.drawPixmap(QPointF(-kBlurMargin, -kBlurMargin), backdrop_);
      QColor tint = dark ? t.bgElevated : t.bgContainer;
      tint.setAlpha(hasBackdrop_ ? 165 : 242);
      p.fillPath(path, tint);

      // glass rim/sheen base: the theme's glassRim override when set (charcoal uses
      // a soft neutral grey) so the edge never reads as a stark white border.
      const QColor rimBase = themeGlassRim(t);
      auto rimAlpha = [&rimBase](int a) {
        QColor c = rimBase;
        c.setAlpha(a);
        return c;
      };

      QLinearGradient sheen(0, 0, 0, body.height());
      sheen.setColorAt(0.0, rimAlpha(dark ? 30 : 110));
      sheen.setColorAt(0.45, rimAlpha(0));
      sheen.setColorAt(1.0, rimAlpha(dark ? 8 : 30));
      p.fillRect(body, sheen);
      p.restore();

      // glass rim: bright top-left, dim middle, soft bottom-right
      QLinearGradient rim(body.topLeft(), body.bottomRight());
      rim.setColorAt(0.0, rimAlpha(dark ? 120 : 220));
      rim.setColorAt(0.5, rimAlpha(dark ? 24 : 60));
      rim.setColorAt(1.0, rimAlpha(dark ? 80 : 170));
      p.setBrush(Qt::NoBrush);
      p.setPen(QPen(QBrush(rim), 1.0));
      p.drawRoundedRect(body.adjusted(0.5, 0.5, -0.5, -0.5), kRadius - 0.5, kRadius - 0.5);
    }

    // hover pill
    if (hoverOpacity_ > 0.01 && !hoverRect_.isNull()) {
      QColor c = pillColor_;
      c.setAlphaF(c.alphaF() * hoverOpacity_);
      p.setPen(Qt::NoPen);
      p.setBrush(c);
      p.drawRoundedRect(hoverRect_, kPillRadius, kPillRadius);
    }

    // rows
    const bool anyIcon = hasIcons();
    const QFontMetricsF fm(font());
    p.setFont(font());
    for (int i = 0; i < items_.size(); ++i) {
      const GlassMenuItem &it = items_[i];
      const QRectF r = rects_[i];

      if (it.isSeparator) {
        if (!customGlass) {
          p.setPen(QPen(t.border, 1));
          const qreal y = r.center().y();
          p.drawLine(QPointF(r.left() + kHPad - 2, y), QPointF(r.right() - kHPad + 2, y));
        }
        continue;
      }

      if (it.isHeader) {
        qreal hx = r.left() + kHPad;
        const qreal textRight = r.right() - kHPad - (!it.trailingIcon.isNull() ? 28 : 0);
        if (!it.icon.isNull()) {
          const qreal iconSize = it.sublabel.isEmpty() ? kIcon : 28;
          const QPixmap pm = it.icon.pixmap(QSize(int(iconSize), int(iconSize)), devicePixelRatioF());
          p.drawPixmap(QPointF(hx, r.center().y() - iconSize / 2), pm);
          hx += iconSize + kGap;
        }
        QFont nameFont = font();
        nameFont.setBold(true);
        p.setFont(nameFont);
        p.setPen(t.textPrimary);
        if (it.sublabel.isEmpty()) {
          p.drawText(QRectF(hx, r.top(), textRight - hx, r.height()),
                     Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, it.label);
        } else {
          QFont subFont = font();
          if (subFont.pointSizeF() > 0)
            subFont.setPointSizeF(qMax(9.0, subFont.pointSizeF() * 0.85));
          p.drawText(QRectF(hx, r.top() + 8, textRight - hx, 16),
                     Qt::AlignLeft | Qt::AlignTop | Qt::TextSingleLine, it.label);
          p.setFont(subFont);
          p.setPen(t.textSecondary);
          p.drawText(QRectF(hx, r.top() + 25, textRight - hx, 15),
                     Qt::AlignLeft | Qt::AlignTop | Qt::TextSingleLine, it.sublabel);
        }
        if (!it.trailingIcon.isNull()) {
          const QPixmap pm = it.trailingIcon.pixmap(QSize(int(kIcon), int(kIcon)), devicePixelRatioF());
          p.drawPixmap(QPointF(r.right() - kHPad - kIcon, r.center().y() - kIcon / 2), pm);
        }
        continue;
      }

      const bool hot = (i == hover_) && !it.disabled;
      qreal tx = r.left() + kHPad;

      if (!it.icon.isNull()) {
        const QPixmap pm = it.icon.pixmap(QSize(int(kIcon), int(kIcon)), devicePixelRatioF(),
                                          it.disabled ? QIcon::Disabled : QIcon::Normal);
        p.drawPixmap(QPointF(tx, r.center().y() - kIcon / 2), pm);
      }
      if (anyIcon)
        tx += kIcon + kGap;

      p.setPen(textColor(it, hot));
      p.drawText(QRectF(tx, r.top(), r.right() - tx - kHPad, r.height()),
                 Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, it.label);

      if (!it.shortcut.isEmpty()) {
        const qreal sw = fm.horizontalAdvance(it.shortcut);
        QColor sc = hot ? hotTextColor(t).lighter(120) : theme().textTertiary;
        if (it.disabled)
          sc.setAlphaF(sc.alphaF() * 0.35);
        p.setPen(sc);
        p.drawText(QRectF(r.right() - kHPad - sw, r.top(), sw, r.height()),
                   Qt::AlignVCenter | Qt::AlignRight | Qt::TextSingleLine, it.shortcut);
      }

      if (it.chevron && it.shortcut.isEmpty()) {
        const QPixmap pm = iconPixmap(QStringLiteral("chevron-right"), 12,
                                      hot ? hotTextColor(t) : t.textTertiary, devicePixelRatioF());
        p.drawPixmap(QPointF(r.right() - kHPad - 12, r.center().y() - 6), pm);
      }
    }
  }

  // -- input -------------------------------------------------------------
  void mouseMoveEvent(QMouseEvent *e) override { setHover(indexAt(toBody(e->position()))); }

  void leaveEvent(QEvent *) override { setHover(-1); }

  void mousePressEvent(QMouseEvent *e) override
  {
    const QPointF b = toBody(e->position());
    if (!QRectF(0, 0, body_.width(), body_.height()).contains(b)) {
      dismiss(); // click on the transparent shadow margin
      return;
    }
    pressed_ = true;
    setHover(indexAt(b));
  }

  void mouseReleaseEvent(QMouseEvent *e) override
  {
    // ignore the release of the right-click that opened us
    if (!pressed_)
      return;
    pressed_ = false;
    const QPointF b = toBody(e->position());
    // Header trailing button (e.g. "show in file manager" in a header row).
    for (int i = 0; i < items_.size(); ++i) {
      if (!items_[i].isHeader || items_[i].trailingIcon.isNull())
        continue;
      const QRectF &r = rects_[i];
      if (QRectF(r.right() - kHPad - 28, r.top(), 28, r.height()).contains(b)) {
        selectTrailing(i);
        return;
      }
    }
    const int i = indexAt(b);
    if (i >= 0)
      select(i);
  }

  void keyPressEvent(QKeyEvent *e) override
  {
    switch (e->key()) {
    case Qt::Key_Escape:
      dismiss();
      break;
    case Qt::Key_Down:
      step(+1);
      break;
    case Qt::Key_Up:
      step(-1);
      break;
    case Qt::Key_Home:
      hover_ = -1;
      step(+1);
      break;
    case Qt::Key_End:
      hover_ = -1;
      step(-1);
      break;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Space:
      if (hover_ >= 0)
        select(hover_);
      break;
    default:
      QWidget::keyPressEvent(e);
    }
  }

  void hideEvent(QHideEvent *e) override
  {
    QWidget::hideEvent(e);
    if (!closedEmitted_) {
      closedEmitted_ = true;
      emit closed();
      deleteLater();
    }
  }

  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (!closing_) {
      switch (event->type()) {
      case QEvent::Move:
      case QEvent::Resize:
      case QEvent::Hide:
      case QEvent::Destroy:
        dismiss();
        break;
      default:
        break;
      }
    }
    return QWidget::eventFilter(watched, event);
  }

private:
  qreal scaleNow() const { return 0.9 + 0.1 * qMax(0.0, progress_); }
  bool hasIcons() const
  {
    for (const auto &it : items_)
      if (!it.icon.isNull())
        return true;
    return false;
  }

  QColor textColor(const GlassMenuItem &it, bool hot) const
  {
    const Theme &t = theme();
    if (hot)
      return hotTextColor(t);
    QColor c = it.destructive ? t.danger : t.textPrimary;
    if (it.disabled)
      c.setAlphaF(c.alphaF() * 0.35);
    return c;
  }

  void layoutItems()
  {
    const QFontMetricsF fm(font());
    const bool anyIcon = hasIcons();
    qreal textW = 0;
    for (const auto &it : items_) {
      if (it.isSeparator)
        continue;
      qreal wi = fm.horizontalAdvance(it.label);
      if (it.isHeader) {
        if (!it.sublabel.isEmpty())
          wi = qMax(wi, fm.horizontalAdvance(it.sublabel));
        if (!it.icon.isNull())
          wi += (it.sublabel.isEmpty() ? kIcon : 28) + kGap;
        if (!it.trailingIcon.isNull())
          wi += 28;
      } else if (!it.shortcut.isEmpty()) {
        wi += 2 * kGap + fm.horizontalAdvance(it.shortcut);
      }
      textW = qMax(textW, wi);
    }

    const qreal w = qMax(kMinW, 2 * kPad + 2 * kHPad + (anyIcon ? kIcon + kGap : 0) + textW);
    qreal y = kPad;
    rects_.clear();
    for (const auto &it : items_) {
      const qreal h = it.isSeparator ? kSepH
          : it.isHeader                    ? (it.sublabel.isEmpty() ? kHeaderH : kHeaderSubH)
                                           : kItemH;
      rects_.append(QRectF(kPad, y, w - 2 * kPad, h));
      y += h;
    }
    body_ = QSizeF(w, y + kPad);
  }

  // window coords -> body coords (undoing the open animation's scale)
  QPointF toBody(const QPointF &wp) const
  {
    const QPointF p = wp - QPointF(kShadow, kShadow) - origin_;
    const qreal s = scaleNow();
    return QPointF(p.x() / s, p.y() / s) + origin_;
  }

  int indexAt(const QPointF &bp) const
  {
    for (int i = 0; i < items_.size(); ++i)
      if (!items_[i].isSeparator && !items_[i].isHeader && !items_[i].disabled && rects_[i].contains(bp))
        return i;
    return -1;
  }

  void setHover(int idx)
  {
    if (idx == hover_)
      return;
    const int prev = hover_;
    hover_ = idx;

    if (idx < 0) {
      animateFade(0.0);
    } else {
      const QRectF target = rects_[idx];
      const Theme &t = theme();
      // Hover pill: subtle tint (charcoal hoverTint) instead of solid white
      // accent; destructive items keep the danger color.
      pillColor_ = items_[idx].destructive ? t.danger : themeHoverTint(t);

      if (prev < 0 && hoverOpacity_ < 0.05) {
        rectAnim_->stop();
        hoverRect_ = target; // appear in place, no slide from nowhere
      } else {
        rectAnim_->stop();
        rectAnim_->setStartValue(hoverRect_);
        rectAnim_->setEndValue(target);
        rectAnim_->start();
      }
      animateFade(1.0);
    }
    update();
  }

  void animateFade(qreal to)
  {
    fadeAnim_->stop();
    fadeAnim_->setStartValue(hoverOpacity_);
    fadeAnim_->setEndValue(to);
    fadeAnim_->start();
  }

  void step(int dir)
  {
    const int n = items_.size();
    int i = hover_;
    for (int k = 0; k < n; ++k) {
      i = ((i < 0 ? (dir > 0 ? -1 : 0) : i) + dir + n) % n;
      if (!items_[i].isSeparator && !items_[i].isHeader && !items_[i].disabled) {
        setHover(i);
        return;
      }
    }
  }

  void selectTrailing(int i)
  {
    const auto cb = items_[i].onTrailingSelect;
    dismiss();
    if (cb)
      QTimer::singleShot(0, this, [cb] { cb(); });
  }

  void select(int i)
  {
    if (items_[i].onSelectWithRect) {
      const auto cb = items_[i].onSelectWithRect;
      // Global row rect (body coords -> widget coords -> global), captured
      // before dismiss so submenu anchoring uses the clicked row.
      const QRectF &r = rects_[i];
      const QPointF topLeft =
          QPointF(kShadow, kShadow) + origin_ + (r.topLeft() - origin_) * scaleNow();
      const QRect globalRect(mapToGlobal(topLeft.toPoint()),
                             QSize(qRound(r.width() * scaleNow()), qRound(r.height() * scaleNow())));
      dismiss();
      QTimer::singleShot(0, this, [cb, globalRect] { cb(globalRect); });
      return;
    }
    const auto cb = items_[i].onSelect;
    dismiss();
    if (cb)
      QTimer::singleShot(0, this, [cb] { cb(); });
  }

  QVector<GlassMenuItem> items_;
  QVector<QRectF> rects_;
  QSizeF body_;
  QPointF origin_;

  QPixmap backdrop_;
  bool hasBackdrop_ = false;

  QVariantAnimation *anim_ = nullptr;
  QVariantAnimation *rectAnim_ = nullptr;
  QVariantAnimation *fadeAnim_ = nullptr;
  qreal progress_ = 0;
  bool closing_ = false;
  bool closedEmitted_ = false;
  bool pressed_ = false;

  int hover_ = -1;
  QRectF hoverRect_;
  qreal hoverOpacity_ = 0;
  QColor pillColor_;

  QPointer<QWidget> anchor_;
};

// ---------------------------------------------------------------------------
// ContextMenu (the area)
// ---------------------------------------------------------------------------
ContextMenu::ContextMenu(QWidget *parent) : QWidget(parent)
{
  auto *lay = new QVBoxLayout(this);
  lay->setContentsMargins(0, 0, 0, 0);
}

void ContextMenu::setItems(const QVector<GlassMenuItem> &items) { items_ = items; }

void ContextMenu::setContent(QWidget *content) { layout()->addWidget(content); }

void ContextMenu::setMenuLabel(const QString &label)
{
  label_ = label;
  setAccessibleName(label);
}

void ContextMenu::openAt(const QPoint &globalPos)
{
  if (items_.isEmpty())
    return;
  if (popup_)
    popup_->dismiss();

  auto *popup = new GlassMenuPopup(items_, label_, this);
  popup_ = popup;
  connect(popup, &GlassMenuPopup::closed, this, [this] { emit openChanged(false); });
  emit openChanged(true);
  popup->popup(globalPos);
}

void ContextMenu::openAt(QWidget *anchor)
{
  if (!anchor)
    return;
  openAt(anchor->mapToGlobal(anchor->rect().topLeft()));
  if (popup_)
    popup_->followAnchor(anchor);
}

void ContextMenu::contextMenuEvent(QContextMenuEvent *e)
{
  if (disabled_ || items_.isEmpty()) {
    e->ignore(); // let the parent / system handle it
    return;
  }
  e->accept();
  openAt(e->globalPos());
}

void showGlassMenu(QWidget *owner, const QVector<GlassMenuItem> &items,
                   const QPoint &globalPos, const QString &label)
{
  if (items.isEmpty())
    return;
  auto *menu = new ContextMenu(owner);
  menu->setItems(items);
  menu->setMenuLabel(label);
  QObject::connect(menu, &ContextMenu::openChanged, menu, [menu](bool open) {
    if (!open)
      menu->deleteLater();
  });
  menu->openAt(globalPos);
}

} // namespace lazycoder

#include "glasscontextmenu.moc"

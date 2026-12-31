#include "glassdialog.h"

#include "glassbutton.h"

#include "core/hig.h"
#include "glasspaint.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"

#include <QApplication>
#include <QBoxLayout>
#include <QEasingCurve>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QStaticText>
#include <QTextOption>
#include <QVariantAnimation>
#include <QVBoxLayout>

namespace lazycoder {

namespace {
constexpr int kShadowMargin = 40; // transparent margin around the card for its shadow
constexpr int kBlurMargin = 24;
constexpr int kCardWidth = 320; // width of the glass itself
constexpr qreal kRadius = 28;
constexpr int kSide = hig::spacing::xxl;   // 24: HIG grid
constexpr int kTop = hig::spacing::xxl;    // 24
constexpr int kBottom = hig::spacing::xl;  // 20
}

// Wrapped-text height at a fixed width (for the painted title/description).
qreal wrappedTextHeight(const QString &text, const QFont &font, qreal width)
{
  if (text.isEmpty())
    return 0;
  QStaticText st(text);
  st.setTextWidth(width);
  QTextOption opt;
  opt.setWrapMode(QTextOption::WordWrap);
  opt.setAlignment(Qt::AlignHCenter);
  st.setTextOption(opt);
  st.prepare(QTransform(), font);
  return st.size().height();
}

// ---------------------------------------------------------------------------
// The glass card: title, description, actions. Paints its own glass.
// Title/description are painted directly (not QLabels): QLabel background
// painting inside translucent cards produced opaque bars behind the text
// that could not be suppressed reliably via background-role/autofill flags.
// ---------------------------------------------------------------------------
class DialogCard : public QWidget {
public:
  explicit DialogCard(QWidget *parent) : QWidget(parent)
  {
    // Translucent so render() snapshots keep transparent margins (without
    // it, render() fills them with the palette background — a hard-edged
    // rectangle over the scrim around the glass body).
    setAttribute(Qt::WA_TranslucentBackground);
    layout_ = new QVBoxLayout(this);
    layout_->setContentsMargins(kShadowMargin + kSide, kShadowMargin + kTop,
                                kShadowMargin + kSide, kShadowMargin + kBottom);
    layout_->setSpacing(hig::spacing::sm);

    actionsLayout_ = new QBoxLayout(QBoxLayout::LeftToRight);
    actionsLayout_->setSpacing(hig::spacing::sm);        // + the buttons' own 2px ring each side
    actionsLayout_->setContentsMargins(-2, 12, -2, -2); // cancel the ring so pills align to the card
    layout_->addLayout(actionsLayout_);
  }

  QFont titleFont() const
  {
    QFont f = font();
    f.setBold(true);
    if (f.pointSizeF() > 0)
      f.setPointSizeF(f.pointSizeF() * 1.1);
    return f;
  }

  // Height of the painted title+description block at `width`.
  int textBlockHeight(int width) const
  {
    const int titleH = qCeil(wrappedTextHeight(titleText_, titleFont(), width));
    const int descH = qCeil(wrappedTextHeight(descText_, font(), width));
    return titleH + (descH > 0 ? 6 + descH : 0);
  }

  // Reserve the text block's height in the layout so the actions sit below
  // the painted text and totalHeightForWidth() yields the right card height.
  void setTextBlockHeight(int height)
  {
    layout_->setContentsMargins(kShadowMargin + kSide, kShadowMargin + kTop + height,
                                kShadowMargin + kSide, kShadowMargin + kBottom);
  }

  void setTexts(const QString &title, const QString &desc)
  {
    titleText_ = title;
    descText_ = desc;
    setAccessibleName(title);
    setAccessibleDescription(desc);
    update();
  }

  void applyTheme(bool dark)
  {
    Q_UNUSED(dark);
    dark_ = theme().dark;
    update();
  }

  void setBackdrop(const QPixmap &pm, const QPointF &posInCard)
  {
    backdrop_ = pm;
    backdropPos_ = posInCard;
    update();
  }

  void setContentWidget(QWidget *content)
  {
    if (contentWidget_) {
      layout_->removeWidget(contentWidget_);
      contentWidget_->deleteLater();
      contentWidget_ = nullptr;
    }
    contentWidget_ = content;
    if (contentWidget_) {
      contentWidget_->setParent(this);
      layout_->insertWidget(0, contentWidget_);
    }
  }

  void setActionButtons(const QList<GlassButton *> &buttons)
  {
    while (QLayoutItem *it = actionsLayout_->takeAt(0))
      delete it; // widgets are deleted by the dialog
    actionsLayout_->setDirection(buttons.size() > 2 ? QBoxLayout::TopToBottom
                                                    : QBoxLayout::LeftToRight);
    for (GlassButton *b : buttons) {
      b->setParent(this);
      b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
      b->show();
      actionsLayout_->addWidget(b);
    }
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const QRectF body(kShadowMargin, kShadowMargin, width() - 2 * kShadowMargin,
                      height() - 2 * kShadowMargin);
    if (!backdrop::surface(this, p, body, kRadius, backdrop::Level::Popup))
      glass::paintGlass(p, body, kRadius, backdrop_, backdropPos_, dark_, 22);

    // Painted title/description (centered, wrapped), above the actions.
    const Theme &t = theme();
    const qreal textX = kShadowMargin + kSide;
    const qreal textW = width() - 2 * (kShadowMargin + kSide);
    qreal y = kShadowMargin + kTop;
    const auto drawBlock = [&p, textX, textW, &y](const QString &text, const QFont &fnt,
                                                  const QColor &color) {
      if (text.isEmpty())
        return;
      QStaticText st(text);
      st.setTextWidth(textW);
      QTextOption opt;
      opt.setWrapMode(QTextOption::WordWrap);
      opt.setAlignment(Qt::AlignHCenter);
      st.setTextOption(opt);
      st.prepare(QTransform(), fnt);
      p.setFont(fnt);
      p.setPen(color);
      p.drawStaticText(QPointF(textX, y), st);
      y += st.size().height();
    };
    drawBlock(titleText_, titleFont(), t.textPrimary);
    if (!descText_.isEmpty()) {
      y += 6;
      drawBlock(descText_, font(), t.textSecondary);
    }
  }

private:
  QString titleText_;
  QString descText_;
  QWidget *contentWidget_ = nullptr;
  QVBoxLayout *layout_ = nullptr;
  QBoxLayout *actionsLayout_ = nullptr;
  QPixmap backdrop_;
  QPointF backdropPos_;
  bool dark_ = false;
};

// ---------------------------------------------------------------------------
// GlassDialog (scrim + card)
// ---------------------------------------------------------------------------
GlassDialog::GlassDialog(QWidget *host) : QWidget(host), host_(host)
{
  setAutoFillBackground(false);
  setFocusPolicy(Qt::StrongFocus);
  setFont(uiFont(13));
  hide();
  host->installEventFilter(this);

  card_ = new DialogCard(this);

  anim_ = new QVariantAnimation(this);
  connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
    progress_ = v.toReal();
    update();
  });
  connect(anim_, &QVariantAnimation::finished, this, [this] {
    if (open_) {
      settle();
    } else { // finished closing
      presented_ = false;
      animating_ = false;
      snapshot_ = QPixmap();
      hide();
      if (prevFocus_)
        prevFocus_->setFocus(Qt::OtherFocusReason);
    }
  });

  // little "no" bounce for alert dialogs
  pulse_ = new QVariantAnimation(this);
  pulse_->setDuration(300);
  pulse_->setEasingCurve(QEasingCurve::InOutSine);
  pulse_->setKeyValueAt(0.0, 0.0);
  pulse_->setKeyValueAt(0.35, 1.0);
  pulse_->setKeyValueAt(1.0, 0.0);
  connect(pulse_, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
    pulseValue_ = v.toReal();
    update();
  });
  connect(pulse_, &QVariantAnimation::finished, this, [this] {
    pulseValue_ = 0;
    settle();
  });
}

void GlassDialog::setTitle(const QString &title)
{
  title_ = title;
  card_->setTexts(title_, card_->accessibleDescription());
}

void GlassDialog::setDescription(const QString &description)
{
  card_->setTexts(title_, description);
}

void GlassDialog::setContentWidget(QWidget *content)
{
  card_->setContentWidget(content);
}

void GlassDialog::setCardWidth(int width)
{
  cardWidth_ = qMax(320, width);
}

void GlassDialog::setActions(const QList<GlassButton *> &actions)
{
  for (GlassButton *old : std::as_const(actions_))
    old->deleteLater();
  actions_ = actions;
  card_->setActionButtons(actions_);
  for (GlassButton *b : std::as_const(actions_))
    b->installEventFilter(this); // to keep Tab inside the dialog
}

QRect GlassDialog::glassRect() const
{
  return QRect(card_->pos() + QPoint(kShadowMargin, kShadowMargin),
               card_->size() - QSize(2 * kShadowMargin, 2 * kShadowMargin));
}

// ---- opening / closing ------------------------------------------------------
void GlassDialog::setOpen(bool on)
{
  if (on == open_)
    return;
  open_ = on;

  if (on) {
    if (!presented_) {
      QWidget *fw = QApplication::focusWidget();
      prevFocus_ = (fw && !isAncestorOf(fw)) ? fw : nullptr;
      lastFocus_ = nullptr;
      progress_ = 0;
      prepare();
      presented_ = true;
      raise();
      show();
      beginAnimating();
    } else if (!animating_) {
      beginAnimating();
    }
    animateTo(1.0);
  } else {
    if (!animating_)
      beginAnimating();
    animateTo(0.0);
  }
  emit openChanged(on);
}

// Lay the card out, centre it, and blur what's behind it. Called while the overlay is hidden,
// so grabbing the host captures only the page.
void GlassDialog::prepare()
{
  dark_ = theme().dark;
  card_->applyTheme(dark_);

  const int requestedWidth = cardWidth_ > 0 ? cardWidth_ : kCardWidth;
  const int effectiveWidth = host_->width() > 0
      ? qMin(requestedWidth, qMax(320, host_->width() - 2 * kShadowMargin))
      : requestedWidth;
  const int fullW = effectiveWidth + 2 * kShadowMargin;
  card_->setFixedWidth(fullW);
  card_->setTextBlockHeight(card_->textBlockHeight(effectiveWidth - 2 * kSide));
  card_->layout()->activate();
  // totalHeightForWidth() is -1 here (no item's height depends on width —
  // the painted text height is already folded into the top margin), so use
  // the layout's sizeHint height directly.
  card_->setFixedHeight(card_->layout()->sizeHint().height());

  setGeometry(host_->rect());
  card_->move((width() - card_->width()) / 2, (height() - card_->height()) / 2);
  card_->show(); // keep it "un-hidden" so it can be rendered into the snapshot

  const QRect region = glassRect()
                           .adjusted(-kBlurMargin, -kBlurMargin, kBlurMargin, kBlurMargin)
                           .intersected(host_->rect());
  const QPixmap shot = host_->grab(region);
  if (!shot.isNull())
    card_->setBackdrop(glass::blurPixmap(shot, 18), region.topLeft() - card_->pos());
  else
    card_->setBackdrop(QPixmap(), QPointF());
}

void GlassDialog::animateTo(qreal target)
{
  anim_->stop();
  if (target > 0.5) {
    QEasingCurve spring(QEasingCurve::OutBack);
    spring.setOvershoot(1.0);
    anim_->setEasingCurve(spring);
    anim_->setDuration(240);
  } else {
    anim_->setEasingCurve(QEasingCurve::InCubic);
    anim_->setDuration(130);
  }
  anim_->setStartValue(progress_);
  anim_->setEndValue(target);
  anim_->start();
}

// While animating, the real card is hidden and a snapshot of it is scaled / faded instead
// (child widgets can't be scaled directly).
void GlassDialog::beginAnimating()
{
  if (animating_)
    return;
  QWidget *fw = QApplication::focusWidget();
  if (fw && card_->isAncestorOf(fw))
    lastFocus_ = fw;

  const qreal dpr = devicePixelRatioF();
  QPixmap pm(card_->size() * dpr);
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  card_->render(&pm, QPoint(), QRegion(), QWidget::DrawChildren);
  snapshot_ = pm;

  animating_ = true;
  card_->hide();
  setFocus(Qt::OtherFocusReason); // so Escape works during the animation
}

void GlassDialog::endAnimating()
{
  if (!animating_)
    return;
  animating_ = false;
  snapshot_ = QPixmap();
  card_->show();

  QWidget *f = lastFocus_ ? lastFocus_.data()
                          : (actions_.isEmpty() ? nullptr : static_cast<QWidget *>(actions_.first()));
  if (f)
    f->setFocus(Qt::OtherFocusReason);
  else
    setFocus(Qt::OtherFocusReason);
  update();
}

void GlassDialog::settle()
{
  if (open_ && anim_->state() != QAbstractAnimation::Running
      && pulse_->state() != QAbstractAnimation::Running)
    endAnimating();
}

// ---- dismissing ---------------------------------------------------------------
void GlassDialog::requestClose()
{
  emit openChangeRequested(false);
  if (!controlled_)
    setOpen(false);
}

void GlassDialog::nudge()
{
  if (pulse_->state() == QAbstractAnimation::Running)
    return;
  if (!animating_)
    beginAnimating();
  pulse_->start();
}

void GlassDialog::mousePressEvent(QMouseEvent *e)
{
  e->accept();
  if (!open_ || animating_ || glassRect().contains(e->pos()))
    return;
  if (dismissible_)
    requestClose();
  else
    nudge();
}

void GlassDialog::keyPressEvent(QKeyEvent *e)
{
  e->accept(); // modal: nothing leaks to the page
  if (e->key() == Qt::Key_Escape && open_) {
    if (dismissible_)
      requestClose();
    else
      nudge();
  }
}

// ---- keeping focus inside ---------------------------------------------------
void GlassDialog::cycleFocus(bool forward)
{
  const int n = actions_.size();
  if (n == 0)
    return;
  int idx = -1;
  for (int i = 0; i < n; ++i)
    if (actions_[i] == QApplication::focusWidget())
      idx = i;
  idx = idx < 0 ? (forward ? 0 : n - 1) : (idx + (forward ? 1 : -1) + n) % n;
  actions_[idx]->setFocus(forward ? Qt::TabFocusReason : Qt::BacktabFocusReason);
}

bool GlassDialog::focusNextPrevChild(bool next)
{
  cycleFocus(next);
  return true;
}

bool GlassDialog::eventFilter(QObject *obj, QEvent *ev)
{
  if (obj == host_) {
    if (ev->type() == QEvent::Resize && presented_) {
      setGeometry(host_->rect());
      card_->move((width() - card_->width()) / 2, (height() - card_->height()) / 2);
      card_->setBackdrop(QPixmap(), QPointF()); // stale after a resize: tinted fallback
    }
    return false;
  }
  if (ev->type() == QEvent::KeyPress) {
    const int key = static_cast<QKeyEvent *>(ev)->key();
    if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
      cycleFocus(key == Qt::Key_Tab);
      return true;
    }
  }
  return QWidget::eventFilter(obj, ev);
}

// ---- painting ---------------------------------------------------------------
void GlassDialog::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);

  // scrim
  const qreal prog = qBound(0.0, progress_, 1.0);
  p.fillRect(rect(), QColor(0, 0, 0, int(255 * (dark_ ? 0.50 : 0.30) * prog)));

  // card (as a snapshot, while it animates)
  if (animating_ && !snapshot_.isNull()) {
    p.setOpacity(qBound(0.0, progress_ * 1.8, 1.0));
    const QPointF c = QRectF(card_->geometry()).center();
    const qreal s = 0.92 + 0.08 * progress_ + 0.035 * pulseValue_;
    p.translate(c);
    p.scale(s, s);
    p.translate(-c);
    p.drawPixmap(card_->pos(), snapshot_);
  }
}

} // namespace lazycoder

#include "glassdialog.moc"

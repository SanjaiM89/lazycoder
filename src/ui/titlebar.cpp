#include "ui/titlebar.h"

#include "core/hig.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "ui/glasspaint.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QCursor>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QVariantAnimation>
#include <QWindow>

namespace lazycoder {

namespace {

// .menu-btn: height 28, padding 0 10, radius 8, 13px, text-tertiary, and on
// hover fill-secondary with text-secondary.
class MenuButton : public QAbstractButton {
public:
  explicit MenuButton(const QString &text, QWidget *parent = nullptr)
      : QAbstractButton(parent), text_(text)
  {
    setCursor(Qt::PointingHandCursor);
    setFixedHeight(28);
    const QFontMetrics metrics(uiFont(13));
    setFixedWidth(metrics.horizontalAdvance(text_) + 20);
    setAttribute(Qt::WA_Hover);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    // Background/thumb are painted by MenuBarTrack behind the buttons.
    const bool hot = underMouse() || isDown();
    if (hot)
      backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8,
                        backdrop::Level::Control);
    painter.setPen(hot ? t.textPrimary : t.textTertiary);
    painter.setFont(uiFont(13));
    painter.drawText(rect(), Qt::AlignCenter, text_);
  }

private:
  QString text_;
};

// .win-btn: 28x28, radius 16, text-primary, hover fill-tertiary.
class WindowButton : public QAbstractButton {
public:
  enum Kind { Minimize, Maximize, Close };
  WindowButton(Kind kind, QWidget *parent = nullptr) : QAbstractButton(parent), kind_(kind)
  {
    setFixedSize(28, 28);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setToolTip(kind == Minimize ? QStringLiteral("Minimize")
                               : kind == Maximize ? QStringLiteral("Maximize")
                                                  : QStringLiteral("Close"));
    connect(this, &QAbstractButton::clicked, this, [this] {
      QWidget *w = window();
      if (kind_ == Minimize) w->showMinimized();
      else if (kind_ == Maximize) w->isMaximized() ? w->showNormal() : w->showMaximized();
      else w->close();
    });
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (underMouse() || isDown()) {
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 16,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.dark ? t.fillTertiary : t.bgActive);
        painter.drawRoundedRect(rect(), 16, 16);
      }
    }
    // The Electron build paints these with 12px icons.
    const QString glyph = kind_ == Minimize ? QStringLiteral("window-minimize")
                                            : kind_ == Maximize ? QStringLiteral("window-restore")
                                                                : QStringLiteral("window-close");
    paintIcon(painter, glyph, QRectF(8, 8, 12, 12), t.textPrimary, 1.4);
  }

private:
  Kind kind_;
};

} // namespace

// Segmented track for the four menus: glass capsule + a thumb that
// springs to the hovered/open item and lifts while pressed (the same
// lens treatment as GlassSegmentedControl).
class MenuBarTrack : public QWidget {
public:
  explicit MenuBarTrack(QWidget *parent = nullptr) : QWidget(parent)
  {
    setCursor(Qt::PointingHandCursor);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(0);
    for (const QString &name : {QStringLiteral("File"), QStringLiteral("Edit"),
                                QStringLiteral("View"), QStringLiteral("Window"),
                                QStringLiteral("Help")}) {
      auto *button = new MenuButton(name, this);
      button->installEventFilter(this);
      buttons_.append(button);
      labels_.append(name);
      layout->addWidget(button);
      connect(button, &QAbstractButton::clicked, this, [this, name, button] {
        if (onActivated)
          onActivated(name, button->mapToGlobal(QPoint(0, button->height() + 2)));
      });
    }
    thumbAnim_ = new QVariantAnimation(this);
    thumbAnim_->setDuration(220);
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
    liftAnim_->setDuration(140);
    liftAnim_->setEasingCurve(QEasingCurve::OutCubic);
    connect(liftAnim_, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &value) {
              lift_ = value.toReal();
              update();
            });
    opacityAnim_ = new QVariantAnimation(this);
    opacityAnim_->setDuration(140);
    opacityAnim_->setEasingCurve(QEasingCurve::OutCubic);
    connect(opacityAnim_, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &value) {
              thumbOpacity_ = value.toReal();
              update();
            });
    repaintOnThemeChange(this);
  }

  std::function<void(const QString &, const QPoint &)> onActivated;

  int indexOf(const QString &name) const { return labels_.indexOf(name); }

  void setOpenIndex(int index)
  {
    if (openIndex_ == index)
      return;
    openIndex_ = index;
    retargetThumb();
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override
  {
    const int index = buttons_.indexOf(static_cast<MenuButton *>(watched));
    if (index >= 0) {
      if (event->type() == QEvent::HoverEnter) {
        setHover(index);
      } else if (event->type() == QEvent::HoverLeave) {
        bool overOther = false;
        const QPoint cursorPos = mapFromGlobal(QCursor::pos());
        for (const MenuButton *button : buttons_)
          overOther = overOther || button->geometry().contains(cursorPos);
        if (!overOther)
          setHover(-1);
      } else if (event->type() == QEvent::MouseButtonPress) {
        pressed_ = true;
        setHover(index);
        animateLiftTo(1.0);
      } else if (event->type() == QEvent::MouseButtonRelease) {
        pressed_ = false;
        animateLiftTo(hoverIndex_ >= 0 ? 0.18 : 0.0);
      }
    }
    return QWidget::eventFilter(watched, event);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const qreal radius = height() / 2.0;
    const QRectF track = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const bool glass = backdrop::active();
    if (!glass) {
      painter.setPen(QPen(t.alpha(t.borderTertiary, 0.8), 1));
      painter.setBrush(QBrush(t.alpha(t.fillSecondary, 0.45)));
      painter.drawRoundedRect(track, radius, radius);
    }

    if (thumbOpacity_ > 0.01 && !thumbTo_.isEmpty()) {
      const QRectF base = thumbRect();
      const QRectF grown = base.adjusted(-5 * lift_, -3 * lift_, 5 * lift_, 3 * lift_);
      painter.setOpacity(thumbOpacity_);
      if (glass) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 255, 255, 12));
        painter.drawRoundedRect(grown, grown.height() / 2, grown.height() / 2);
      } else {
        glass::paintGlass(painter, grown, grown.height() / 2, QPixmap(), QPointF(), t.dark,
                          6 + int(6 * lift_));
      }
      painter.setOpacity(1);
    }
  }

private:
  QRectF itemRect(int index) const
  {
    return QRectF(buttons_[index]->geometry());
  }

  QRectF thumbRect() const
  {
    if (thumbTo_.isEmpty())
      return {};
    const qreal t = thumbT_;
    return QRectF(thumbFrom_.x() + (thumbTo_.x() - thumbFrom_.x()) * t,
                  thumbFrom_.y() + (thumbTo_.y() - thumbFrom_.y()) * t,
                  thumbFrom_.width() + (thumbTo_.width() - thumbFrom_.width()) * t,
                  thumbFrom_.height() + (thumbTo_.height() - thumbFrom_.height()) * t);
  }

  int thumbTarget() const { return openIndex_ >= 0 ? openIndex_ : hoverIndex_; }

  void retargetThumb()
  {
    const int target = thumbTarget();
    if (target >= 0) {
      const QRectF rect = itemRect(target);
      thumbFrom_ = thumbRect();
      if (thumbFrom_.isEmpty())
        thumbFrom_ = rect;
      thumbTo_ = rect;
      thumbAnim_->stop();
      thumbAnim_->setStartValue(0.0);
      thumbAnim_->setEndValue(1.0);
      thumbT_ = 0;
      thumbAnim_->start();
      animateOpacityTo(1.0);
    } else {
      animateOpacityTo(0.0);
    }
    update();
  }

  void setHover(int index)
  {
    if (hoverIndex_ == index)
      return;
    hoverIndex_ = index;
    retargetThumb();
    if (!pressed_)
      animateLiftTo(index >= 0 ? 0.18 : 0.0);
  }

  void animateLiftTo(qreal target)
  {
    liftAnim_->stop();
    liftAnim_->setStartValue(lift_);
    liftAnim_->setEndValue(target);
    liftAnim_->start();
  }

  void animateOpacityTo(qreal target)
  {
    opacityAnim_->stop();
    opacityAnim_->setStartValue(thumbOpacity_);
    opacityAnim_->setEndValue(target);
    opacityAnim_->start();
  }

  QVector<MenuButton *> buttons_;
  QStringList labels_;
  int hoverIndex_ = -1;
  int openIndex_ = -1;
  bool pressed_ = false;
  QRectF thumbFrom_;
  QRectF thumbTo_;
  qreal thumbT_ = 1;
  qreal lift_ = 0;
  qreal thumbOpacity_ = 0;
  QVariantAnimation *thumbAnim_ = nullptr;
  QVariantAnimation *liftAnim_ = nullptr;
  QVariantAnimation *opacityAnim_ = nullptr;
};


// Small status pill in the title bar: icon + word, never colour alone.
class TitlePill : public QAbstractButton {
public:
  explicit TitlePill(QWidget *parent = nullptr) : QAbstractButton(parent)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFixedHeight(24);
    repaintOnThemeChange(this);
  }
  void setPill(const QString &dot, const QString &text)
  {
    dotColor_ = dot;
    text_ = text;
    setAccessibleName(text);
    setToolTip(text);
    const QFontMetrics fm(uiFont(11, QFont::Medium));
    setFixedWidth(qMin(170, fm.horizontalAdvance(text) + 30));
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (underMouse())
      backdrop::surface(this, p, r, 12, backdrop::Level::Control);
    QColor tone = dotColor_.isEmpty() ? t.textMuted : QColor(dotColor_);
    if (dotColor_ == QLatin1String("accent")) tone = t.accent;
    else if (dotColor_ == QLatin1String("success")) tone = t.success;
    else if (dotColor_ == QLatin1String("danger")) tone = t.danger;
    p.setPen(Qt::NoPen);
    p.setBrush(tone);
    p.drawEllipse(QPointF(10, height() / 2.0), 3.0, 3.0);
    p.setFont(uiFont(11, QFont::Medium));
    p.setPen(underMouse() ? t.textPrimary : t.textSecondary);
    p.drawText(QRectF(18, 0, width() - 22, height()), Qt::AlignVCenter | Qt::AlignLeft, text_);
  }

private:
  QString dotColor_;
  QString text_;
};

TitleBar::TitleBar(QWidget *parent) : QWidget(parent)
{
  setFixedHeight(metrics::titlebarHeight);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  repaintOnThemeChange(this);

  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(hig::spacing::sm, 0, hig::spacing::sm, 0);
  layout->setSpacing(1);

  auto *logo = new QLabel(this);
  logo->setPixmap(appIcon().pixmap(18, 18));
  logo->setFixedSize(18, 18);
  logo->setAttribute(Qt::WA_TransparentForMouseEvents); // drag still works over it
  layout->addWidget(logo, 0, Qt::AlignVCenter);
  auto *sidebarToggle = new IconButton(QStringLiteral("sidebar"), 15, this);
  sidebarToggle->setFixedSize(28, 28);
  sidebarToggle->setToolTip(QStringLiteral("Toggle sidebar (Ctrl+B)"));
  connect(sidebarToggle, &QAbstractButton::clicked, this, &TitleBar::sidebarToggleRequested);
  layout->insertWidget(1, sidebarToggle, 0, Qt::AlignVCenter);
  layout->addSpacing(8);
  menuBar_ = new MenuBarTrack(this);
  menuBar_->onActivated = [this](const QString &name, const QPoint &pos) {
    emit menuRequested(name, pos);
  };
  layout->addWidget(menuBar_, 0, Qt::AlignVCenter);

  layout->addStretch(1);
  layout->addSpacing(4);

  auto *servicePill = new TitlePill(this);
  servicePill_ = servicePill;
  servicePill->setPill(QStringLiteral("muted"), QStringLiteral("Service stopped"));
  connect(servicePill, &QAbstractButton::clicked, this, [this, servicePill] {
    emit serviceRequested(servicePill->mapToGlobal(QPoint(0, servicePill->height() + 2)));
  });
  layout->addWidget(servicePill, 0, Qt::AlignVCenter);

  auto *inboxPill = new TitlePill(this);
  inboxPill_ = inboxPill;
  inboxPill->setPill(QStringLiteral("muted"), QStringLiteral("Inbox"));
  inboxPill->hide();
  connect(inboxPill, &QAbstractButton::clicked, this, &TitleBar::inboxRequested);
  layout->addWidget(inboxPill, 0, Qt::AlignVCenter);

  auto *idePill = new TitlePill(this);
  idePill_ = idePill;
  idePill->setPill(QStringLiteral("accent"), QStringLiteral("Open Code Editor"));
  idePill->setToolTip(QStringLiteral("Open Code Editor (Ctrl+Shift+I)"));
  connect(idePill, &QAbstractButton::clicked, this, &TitleBar::ideRequested);
  layout->addWidget(idePill, 0, Qt::AlignVCenter);

  layout->addSpacing(hig::spacing::sm);
  layout->addWidget(new WindowButton(WindowButton::Minimize, this));
  layout->addWidget(new WindowButton(WindowButton::Maximize, this));
  layout->addWidget(new WindowButton(WindowButton::Close, this));
}

void TitleBar::setOpenMenu(const QString &name)
{
  if (menuBar_)
    menuBar_->setOpenIndex(menuBar_->indexOf(name));
}

void TitleBar::setServiceState(const QString &state)
{
  serviceState_ = state;
  auto *pill = static_cast<TitlePill *>(servicePill_);
  if (!pill) return;
  if (state == QStringLiteral("running"))
    pill->setPill(QStringLiteral("success"), QStringLiteral("Service running"));
  else if (state == QStringLiteral("error"))
    pill->setPill(QStringLiteral("danger"), QStringLiteral("Service error"));
  else
    pill->setPill(QStringLiteral("muted"), QStringLiteral("Service stopped"));
}

void TitleBar::setInboxCount(int count)
{
  auto *pill = static_cast<TitlePill *>(inboxPill_);
  if (!pill) return;
  if (count <= 0) {
    pill->hide();
    return;
  }
  pill->setPill(QStringLiteral("accent"), QStringLiteral("Inbox %1").arg(count));
  pill->show();
}

void TitleBar::setIdeActive(bool active)
{
  ideActive_ = active;
  if (auto *pill = static_cast<TitlePill *>(idePill_))
    pill->setPill(active ? QStringLiteral("success") : QStringLiteral("accent"),
                  active ? QStringLiteral("Code Editor Active") : QStringLiteral("Open Code Editor"));
}

void TitleBar::setCanGoBack(bool) {}
void TitleBar::setCanGoForward(bool) {}

void TitleBar::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  const Theme &t = theme();
  if (backdrop::active()) return;
  painter.fillRect(rect(), t.bgLayout);
}

void TitleBar::mousePressEvent(QMouseEvent *event)
{
  if (event->button() == Qt::LeftButton && window()->windowHandle()) {
    window()->windowHandle()->startSystemMove();
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void TitleBar::mouseDoubleClickEvent(QMouseEvent *event)
{
  if (event->button() == Qt::LeftButton) {
    window()->isMaximized() ? window()->showNormal() : window()->showMaximized();
    event->accept();
    return;
  }
  QWidget::mouseDoubleClickEvent(event);
}

} // namespace lazycoder

#include "ui/titlebar.h"

#include "ui/icons.h"
#include "ui/widgets.h"

#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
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
    const bool hot = underMouse() || isDown();
    if (hot) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.dark ? t.fillSecondary : t.bgActive);
      painter.drawRoundedRect(rect(), 8, 8);
    }
    painter.setPen(hot ? t.textSecondary : t.textTertiary);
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
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.dark ? t.fillTertiary : t.bgActive);
      painter.drawRoundedRect(rect(), 16, 16);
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

TitleBar::TitleBar(QWidget *parent) : QWidget(parent)
{
  setFixedHeight(metrics::titlebarHeight);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  repaintOnThemeChange(this);

  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(4, 0, 4, 0);
  layout->setSpacing(1);

  back_ = new IconButton(QStringLiteral("arrow-left"), 16, this);
  back_->setFixedSize(28, 28);
  back_->setRadius(16);
  back_->setToolTip(QStringLiteral("Back"));
  back_->setEnabled(false);
  forward_ = new IconButton(QStringLiteral("arrow-right"), 16, this);
  forward_->setFixedSize(28, 28);
  forward_->setRadius(16);
  forward_->setToolTip(QStringLiteral("Forward"));
  forward_->setEnabled(false);
  connect(back_, &QAbstractButton::clicked, this, &TitleBar::backRequested);
  connect(forward_, &QAbstractButton::clicked, this, &TitleBar::forwardRequested);
  layout->addWidget(back_);
  layout->addWidget(forward_);

  layout->addSpacing(6);
  for (const QString &name : {QStringLiteral("File"), QStringLiteral("Edit"),
                              QStringLiteral("View"), QStringLiteral("Help")}) {
    auto *button = new MenuButton(name, this);
    connect(button, &QAbstractButton::clicked, this, [this, name, button] {
      emit menuRequested(name, button->mapToGlobal(QPoint(0, button->height() + 2)));
    });
    layout->addWidget(button);
  }

  layout->addStretch(1);
  layout->addSpacing(6);
  layout->addWidget(new WindowButton(WindowButton::Minimize, this));
  layout->addWidget(new WindowButton(WindowButton::Maximize, this));
  layout->addWidget(new WindowButton(WindowButton::Close, this));
}

void TitleBar::setCanGoBack(bool value) { back_->setEnabled(value); }
void TitleBar::setCanGoForward(bool value) { forward_->setEnabled(value); }

void TitleBar::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.fillRect(rect(), theme().bgLayout);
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

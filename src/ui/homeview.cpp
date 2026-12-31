#include "ui/homeview.h"

#include <QFontInfo>
#include <QFontMetricsF>


#include "core/backgroundstore.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "core/theme.h"
#include "ui/composer.h"
#include "ui/icons.h"
#include "ui/snow.h"
#include "ui/widgets.h"

#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadialGradient>
#include <QVBoxLayout>

namespace lazycoder {

namespace {

constexpr int kHomeWidth = 760;

// The project and model are already shown in the clickable context row.
class HeroTitle : public QWidget {
public:
  explicit HeroTitle(QWidget *parent = nullptr) : QWidget(parent)
  {
    // Transparent over the wallpaper: auto-fill with alpha 0 so repaints
    // erase the previous frame instead of ghosting glyphs on top of it.
    setAutoFillBackground(true);
    QPalette heroPalette;
    heroPalette.setColor(QPalette::Window, QColor(0, 0, 0, 0));
    setPalette(heroPalette);
    setFixedHeight(60);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QString title = width() < 440 ? QStringLiteral("What will you build?")
                                        : QStringLiteral("What would you like to build?");
    QFont font = displayFont(34, QFont::DemiBold);
    font.setLetterSpacing(QFont::PercentageSpacing, 98);
    const qreal advance = QFontMetricsF(font).horizontalAdvance(title);
    if (advance > width() - 8)
      font.setPixelSize(qMax(14, int(QFontInfo(font).pixelSize() * (width() - 8) / advance)));
    painter.setFont(font);
    painter.setPen(t.textPrimary);
    painter.drawText(rect(), Qt::AlignCenter, title);
  }
};

class MetaLink : public QAbstractButton {
public:
  MetaLink(const QString &iconName, QWidget *parent = nullptr) : QAbstractButton(parent), icon_(iconName)
  {
    setFixedHeight(24);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
  }
  void setLabel(const QString &text)
  {
    label_ = text;
    const QFontMetrics metrics(uiFont(11));
    setFixedWidth(qMin(280, metrics.horizontalAdvance(text) + 28));
    update();
  }
  // Over a custom image the meta row sits on a dark scrim, so light text and
  // a translucent hover stay legible in both themes.
  void setOverImage(bool over)
  {
    if (overImage_ == over) return;
    overImage_ = over;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool custom = backdrop::active();
    const QColor fg = custom ? t.textSecondary
                             : (overImage_ ? QColor(255, 255, 255, 225) : t.textTertiary);
    const QColor hover = overImage_ ? QColor(255, 255, 255, 42) : t.bgHover;
    if (underMouse()) {
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 5,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(hover);
        painter.drawRoundedRect(rect(), 5, 5);
      }
    }
    paintIcon(painter, icon_, QRectF(6, 7, 10, 10), fg);
    painter.setFont(uiFont(11));
    painter.setPen(fg);
    const QRectF textRect(21, 0, width() - 26, height());
    painter.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                     QFontMetrics(uiFont(11)).elidedText(label_, Qt::ElideMiddle, int(textRect.width())));
  }

private:
  QString icon_;
  QString label_ = QStringLiteral("No project");
  bool overImage_ = false;
};

} // namespace

HomeView::HomeView(QWidget *parent) : QWidget(parent)
{
  repaintOnThemeChange(this);
  setAutoFillBackground(false);

  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(30, 34, 30, 30);
  outer->addStretch(1);

  auto *center = new QHBoxLayout;
  center->addStretch(1);
  inner_ = new QWidget(this);
  inner_->setMaximumWidth(kHomeWidth);
  inner_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  auto *column = new QVBoxLayout(inner_);
  column->setContentsMargins(0, 0, 0, 0);
  column->setSpacing(0);

  emptyFolder_ = new QWidget(inner_);
  emptyFolder_->setObjectName(QStringLiteral("homeNoProject"));
  auto *emptyLayout = new QVBoxLayout(emptyFolder_);
  emptyLayout->setContentsMargins(0, 0, 0, 0);
  emptyLayout->setSpacing(12);
  auto *emptyIcon = new QLabel(emptyFolder_);
  emptyIcon->setAlignment(Qt::AlignCenter);
  emptyIcon->setPixmap(iconPixmap(QStringLiteral("folder"), 56, theme().textSecondary, 2.0));
  emptyLayout->addWidget(emptyIcon);
  auto *emptyTitle = new QLabel(QStringLiteral("Open Folder"), emptyFolder_);
  emptyTitle->setObjectName(QStringLiteral("homeNoProjectTitle"));
  emptyTitle->setAlignment(Qt::AlignCenter);
  emptyTitle->setFont(displayFont(24, QFont::Medium));
  emptyLayout->addWidget(emptyTitle);
  auto *emptySub = new QLabel(
      QStringLiteral("Open a project folder to start working with LazyCoder."), emptyFolder_);
  emptySub->setObjectName(QStringLiteral("homeNoProjectSub"));
  emptySub->setAlignment(Qt::AlignCenter);
  emptySub->setWordWrap(true);
  emptyLayout->addWidget(emptySub);
  auto *openFolder = new QPushButton(QStringLiteral("  Open Folder…"), emptyFolder_);
  openFolder->setObjectName(QStringLiteral("homeOpenFolderButton"));
  openFolder->setIcon(QIcon(iconPixmap(QStringLiteral("folder"), 16, theme().textSecondary, 2.0)));
  openFolder->setCursor(Qt::PointingHandCursor);
  openFolder->setMinimumHeight(38);
  openFolder->setMinimumWidth(180);
  connect(openFolder, &QPushButton::clicked, this, &HomeView::openFolderRequested);
  emptyLayout->addWidget(openFolder, 0, Qt::AlignHCenter);
  emptyFolder_->hide();
  column->addWidget(emptyFolder_);

  hero_ = new HeroTitle(inner_);
  column->addWidget(hero_);
  column->addSpacing(12);

  composer_ = new Composer(inner_, false);
  composer_->setPlaceholder(
      QStringLiteral("Describe what you want to build, fix, or understand…  (/btw: side question)"));
  connect(composer_, &Composer::submitted, this, &HomeView::submitted);
  connect(composer_, &Composer::modelRequested, this, &HomeView::modelRequested);
  column->addWidget(composer_);
  column->addSpacing(4);

  auto *meta = new QHBoxLayout;
  meta->setContentsMargins(10, 0, 8, 0);
  meta->setSpacing(8);
  auto *project = new MetaLink(QStringLiteral("folder"), inner_);
  connect(project, &QAbstractButton::clicked, this, &HomeView::projectRequested);
  metaProject_ = project;
  meta->addWidget(project);
  meta->addStretch(1);
  auto *model = new MetaLink(QStringLiteral("cpu"), inner_);
  connect(model, &QAbstractButton::clicked, this, [this] {
    // The label names the current model, so it opens the selector just like
    // the composer's model chip (it used to jump straight to Settings).
    if (composer_) composer_->showModelPopover();
  });
  metaModel_ = model;
  meta->addWidget(model);
  column->addLayout(meta);

  center->addWidget(inner_, 100, Qt::AlignTop); // dominant factor: fill to the cap (see task composer host)
  center->addStretch(1);
  outer->addLayout(center);
  outer->addStretch(1);

  setWorkspace({});
  setModel(QStringLiteral("Configure a model"), false);
  connect(&BackgroundStore::instance(), &BackgroundStore::changed, this,
          [this] { refreshBackground(); });
  refreshBackground();

  // Added last so it stacks above the page; clicks pass straight through.
  auto *snowfall = new snow::Snowfall(this, composer_);
  snowfall->setObjectName(QStringLiteral("snowfall"));
  snowfall->setVisible(snow::enabled());
}

void HomeView::setWorkspace(const QString &path)
{
  const bool noProject = path.isEmpty();
  const QString name = noProject ? QString() : QFileInfo(QDir::cleanPath(path)).fileName();
  static_cast<MetaLink *>(metaProject_)->setLabel(noProject ? QStringLiteral("Open Folder") : name);
  if (hero_) hero_->setVisible(!noProject);
  if (composer_) composer_->setVisible(!noProject);
  if (metaProject_) metaProject_->setVisible(!noProject);
  if (metaModel_) metaModel_->setVisible(!noProject);
  if (emptyFolder_) emptyFolder_->setVisible(noProject);
  if (auto *snowfall = findChild<QWidget *>(QStringLiteral("snowfall")))
    snowfall->setVisible(!noProject && snow::enabled());
}

void HomeView::setModel(const QString &label, bool connected)
{
  static_cast<MetaLink *>(metaModel_)->setLabel(label);
  composer_->setModelLabel(label, connected);
}

void HomeView::setBusy(bool busy)
{
  composer_->setBusy(busy);
}

void HomeView::setCompact(bool compact)
{
  compact_ = compact;
  inner_->setMaximumWidth(compact ? 592 : kHomeWidth);
}

void HomeView::setSendKey(const QString &) {}

void HomeView::focusInput() { composer_->focusInput(); }

void HomeView::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  if (!animations_ || animated_) return;
  animated_ = true;
  fadeIn(inner_, 340, 20);
}

void HomeView::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  maskedArt_ = QImage();
  backgroundCover_ = QImage();
}

void HomeView::refreshBackground()
{
  const BackgroundStore &store = BackgroundStore::instance();
  const QString path = store.activePath();
  if (path != backgroundPath_) {
    backgroundPath_ = path;
    backgroundSource_ = path.isEmpty() ? QImage() : QImage(path);
    backgroundCover_ = QImage();
    if (backgroundSource_.isNull()) backgroundPath_.clear();
  }
  const bool active = !backgroundSource_.isNull();
  const bool focused = active && store.focused();
  customActive_ = active;
  if (hero_) hero_->setVisible(!focused);
  if (composer_) composer_->setBackdropActive(active || backdrop::active());
  if (auto *project = static_cast<MetaLink *>(metaProject_)) project->setOverImage(active);
  if (auto *model = static_cast<MetaLink *>(metaModel_)) model->setOverImage(active);
  update();
}

void HomeView::paintCustomBackdrop(QPainter &painter)
{
  const qreal dpr = devicePixelRatioF() > 0 ? devicePixelRatioF() : 1.0;
  if (backgroundCover_.isNull() || coverSize_ != size() || !qFuzzyCompare(coverDpr_, dpr)) {
    const QSize pixels = (QSizeF(size()) * dpr).toSize();
    QImage cover(pixels, QImage::Format_ARGB32_Premultiplied);
    cover.fill(Qt::transparent);
    QPainter coverPainter(&cover);
    coverPainter.setRenderHint(QPainter::Antialiasing, true);
    paintImageCover(coverPainter, QRectF(QPointF(0, 0), QSizeF(pixels)), backgroundSource_);
    coverPainter.end();
    cover.setDevicePixelRatio(dpr);
    backgroundCover_ = cover;
    coverSize_ = size();
    coverDpr_ = dpr;
  }
  if (!backgroundCover_.isNull()) painter.drawImage(QPointF(0, 0), backgroundCover_);
  const int alpha = qRound(BackgroundStore::instance().dim() / 100.0 * 255.0);
  painter.fillRect(rect(), QColor(8, 10, 14, alpha));
}

void HomeView::paintBackdrop(QPainter &painter)
{
  const Theme &t = theme();
  const QRectF bounds = rect();

  QRadialGradient glowOne(bounds.topLeft() + QPointF(140, -260), 380);
  glowOne.setColorAt(0, t.alpha(t.primary, 0.11));
  glowOne.setColorAt(1, Qt::transparent);
  painter.fillRect(bounds, glowOne);

  QRadialGradient glowTwo(bounds.bottomRight() - QPointF(120, -80), 320);
  glowTwo.setColorAt(0, QColor(203, 183, 132, 26));
  glowTwo.setColorAt(1, Qt::transparent);
  painter.fillRect(bounds, glowTwo);

  // Wallpaper in the bottom-right, masked with a radial fade at 16% opacity.
  if (maskedArt_.isNull() && width() > 100 && height() > 100) {
    const QPixmap source(QStringLiteral(":/resources/wallpaper.webp"));
    if (!source.isNull()) {
      const int targetWidth = int(width() * 0.58);
      QImage art = source.scaledToWidth(targetWidth, Qt::SmoothTransformation)
                       .toImage()
                       .convertToFormat(QImage::Format_ARGB32_Premultiplied);
      QImage masked(art.size(), QImage::Format_ARGB32_Premultiplied);
      masked.fill(Qt::transparent);
      QPainter maskPainter(&masked);
      maskPainter.drawImage(0, 0, art);
      QRadialGradient fade(QPointF(masked.width() * 0.72, masked.height() * 0.74),
                           qMax(masked.width(), masked.height()) * 0.55);
      fade.setColorAt(0.0, QColor(0, 0, 0, 255));
      fade.setColorAt(0.34, QColor(0, 0, 0, 235));
      fade.setColorAt(0.58, QColor(0, 0, 0, 140));
      fade.setColorAt(0.78, QColor(0, 0, 0, 0));
      maskPainter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
      maskPainter.fillRect(masked.rect(), fade);
      maskedArt_ = masked;
    }
  }
  if (!maskedArt_.isNull()) {
    painter.save();
    painter.setOpacity(0.16);
    painter.drawImage(QPointF(width() - maskedArt_.width(), height() - maskedArt_.height() * 0.88), maskedArt_);
    painter.restore();
  }
}

void HomeView::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  // Custom appearance: the window owns a sharp wallpaper behind every
  // surface, so Home stays transparent and skips the bundled artwork.
  if (backdrop::active()) return;
  painter.fillRect(rect(), theme().bgContainer);
  if (customActive_) paintCustomBackdrop(painter);
  else paintBackdrop(painter);
}

} // namespace lazycoder

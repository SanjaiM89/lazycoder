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

// "What can LazyCode help you build?" (index.html line 159) with the product
// name in the accent colour, at the 46px / -0.045em display size.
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

  void setWorkspace(const QString &name)
  {
    workspace_ = name;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    QFont font = displayFont(46, QFont::Medium);

    struct Run { QString text; QColor color; };
    QVector<Run> runs{
        {QStringLiteral("What can "), t.textPrimary},
        {QStringLiteral("LazyCode"), t.accent},
        {QStringLiteral(" help you build"), t.textPrimary},
    };
    // app.js updateHomeCopy: "... build in <workspace>?".
    if (!workspace_.isEmpty()) {
      runs.append({QStringLiteral(" in "), t.textPrimary});
      runs.append({workspace_, t.textSecondary});
    }
    runs.append({QStringLiteral("?"), t.textPrimary});
    auto measure = [&](const QFont &candidate) {
      const QFontMetricsF metrics(candidate);
      qreal width = 0;
      for (const Run &run : runs) width += metrics.horizontalAdvance(run.text);
      return width;
    };
    int px = QFontInfo(font).pixelSize();
    while (px > 26 && measure(font) > width() - 8) {
      --px;
      font.setPixelSize(px);
    }
    painter.setFont(font);
    const QFontMetricsF metrics(font);
    qreal total = 0;
    for (const Run &run : runs) total += metrics.horizontalAdvance(run.text);
    qreal x = (width() - total) / 2.0;
    const qreal baseline = height() / 2.0 + metrics.ascent() / 2.0 - 3;
    for (const Run &run : runs) {
      painter.setPen(run.color);
      painter.drawText(QPointF(x, baseline), run.text);
      x += metrics.horizontalAdvance(run.text);
    }
  }

private:
  QString workspace_;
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
  inner_->setMaximumWidth(941); // rendered 1476px at 1858px window, cut 25% then 15%
  inner_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  auto *column = new QVBoxLayout(inner_);
  column->setContentsMargins(0, 0, 0, 0);
  column->setSpacing(0);

  hero_ = new HeroTitle(inner_);
  column->addWidget(hero_);
  column->addSpacing(12);

  composer_ = new Composer(inner_, false);
  composer_->setPlaceholder(
      QStringLiteral("Describe what you want to build, fix, or understand…  (/btw: side question)"));
  connect(composer_, &Composer::submitted, this, &HomeView::submitted);
  connect(composer_, &Composer::modelRequested, this, &HomeView::modelRequested);
  column->addWidget(composer_);
  column->addSpacing(15);

  auto *meta = new QHBoxLayout;
  meta->setSpacing(9);
  meta->addStretch(1);
  auto *project = new MetaLink(QStringLiteral("folder"), inner_);
  connect(project, &QAbstractButton::clicked, this, &HomeView::projectRequested);
  metaProject_ = project;
  meta->addWidget(project);
  auto *separator = new QLabel(QStringLiteral("·"), inner_);
  separator->setFont(uiFont(11));
  separator->setPalette(QPalette(theme().textMuted));
  metaSeparator_ = separator;
  meta->addWidget(separator);
  auto *model = new MetaLink(QStringLiteral("cpu"), inner_);
  connect(model, &QAbstractButton::clicked, this, &HomeView::modelRequested);
  metaModel_ = model;
  meta->addWidget(model);
  meta->addStretch(1);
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
  workspace_ = path;
  const QString name = path.isEmpty() ? QString() : QFileInfo(QDir::cleanPath(path)).fileName();
  if (auto *hero = static_cast<HeroTitle *>(hero_)) hero->setWorkspace(name);
  static_cast<MetaLink *>(metaProject_)->setLabel(path.isEmpty() ? QStringLiteral("Choose a project folder")
                                                                : name);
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
  inner_->setMaximumWidth(compact ? 592 : 941);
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
  if (metaSeparator_) {
    QPalette palette = metaSeparator_->palette();
    palette.setColor(QPalette::WindowText,
                     active ? QColor(255, 255, 255, 170) : theme().textMuted);
    metaSeparator_->setPalette(palette);
  }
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

#include "ui/homeview.h"

#include <QFontInfo>
#include <QFontMetricsF>
#include <QtMath>


#include "core/backgroundstore.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "core/theme.h"
#include "ui/composer.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QLabel>
#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadialGradient>
#include <QVariantAnimation>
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

struct CardLayout {
  int titleY = 0;
  int titleHeight = 0;
  int subtitleY = 0;
  int bodyHeight = 0;
  int totalHeight = 0;
  int titleLineHeight = 0;
  int bodyLineHeight = 0;
  QStringList titleLines;
  QStringList bodyLines;
};

static int lineHeight(const QFont &font)
{
  return qMax(1, qCeil(QFontMetricsF(font).height()));
}

// Word wrap matching the painting: breaks on spaces and overflows long words.
static QStringList wrapText(const QString &text, const QFont &font, int maxWidth)
{
  const QFontMetricsF metrics(font);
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
        while (take < word.size()
               && metrics.horizontalAdvance(word.left(take + 1)) <= maxWidth)
          ++take;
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

static CardLayout measureCard(int width, const QString &title, const QString &subtitle)
{
  constexpr int kTop = 11;
  constexpr int kIcon = 25;
  constexpr int kGap = 6;
  constexpr int kTitleGap = 2;
  constexpr int kBottom = 11;

  CardLayout layout;
  layout.titleY = kTop + kIcon + kGap;
  const QFont titleFont = uiFont(12, QFont::DemiBold);
  const QFont bodyFont = uiFont(10);
  layout.titleLineHeight = lineHeight(titleFont);
  layout.bodyLineHeight = lineHeight(bodyFont);

  layout.titleLines = wrapText(title, titleFont, qMax(1, width - 30));
  layout.titleHeight = qMax(1, layout.titleLines.size()) * layout.titleLineHeight;
  layout.subtitleY = layout.titleY + layout.titleHeight + kTitleGap;
  layout.bodyLines = wrapText(subtitle, bodyFont, qMax(1, width - 34));
  if (layout.bodyLines.size() > 2) {
    layout.bodyLines = layout.bodyLines.mid(0, 2);
    QString &last = layout.bodyLines[1];
    const QFontMetricsF metrics(bodyFont);
    const int maxW = qMax(1, width - 34);
    while (!last.isEmpty() && metrics.horizontalAdvance(last + QStringLiteral("\u2026")) > maxW)
      last.chop(1);
    last += QStringLiteral("\u2026");
  }
  layout.bodyHeight = qMax(1, layout.bodyLines.size()) * layout.bodyLineHeight;
  layout.totalHeight = layout.subtitleY + layout.bodyHeight + kBottom;
  return layout;
}

class SuggestionCard : public QAbstractButton {
public:
  SuggestionCard(const QString &iconName, const QString &title, const QString &subtitle,
                 const QString &prompt, QWidget *parent = nullptr)
      : QAbstractButton(parent), icon_(iconName), title_(title), subtitle_(subtitle), prompt_(prompt)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setToolTip(prompt);
    repaintOnThemeChange(this);
  }
  QString prompt() const { return prompt_; }
  void setCompact(bool) { updateGeometry(); update(); }

  QSize sizeHint() const override
  {
    return QSize(180, measureCard(180, title_, subtitle_).totalHeight);
  }

  bool hasHeightForWidth() const override { return true; }

  int heightForWidth(int w) const override
  {
    return w > 0 ? measureCard(w, title_, subtitle_).totalHeight : 0;
  }

protected:
  void enterEvent(QEnterEvent *) override { animateTo(1.0); }
  void leaveEvent(QEvent *) override { animateTo(0.0); }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const qreal hover = hover_;
    const auto mix = [](const QColor &a, const QColor &b, qreal amount) {
      return QColor(int(a.red() + (b.red() - a.red()) * amount),
                    int(a.green() + (b.green() - a.green()) * amount),
                    int(a.blue() + (b.blue() - a.blue()) * amount),
                    int(a.alpha() + (b.alpha() - a.alpha()) * amount));
    };
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5 - 2 * hover);
    if (!backdrop::surface(this, painter, bounds, 8, backdrop::Level::Card)) {
      painter.setPen(QPen(mix(t.borderTertiary, t.border, hover), 1));
      QColor background = t.bgContainer;
      background.setAlphaF(0.76 + 0.24 * hover);
      painter.setBrush(background);
      painter.drawRoundedRect(bounds, 10, 10);
    }

    painter.setPen(Qt::NoPen);
    painter.setBrush(t.primarySoft);
    painter.drawRoundedRect(QRectF(11, 11, 25, 25), 6, 6);
    paintIcon(painter, icon_, QRectF(16.5, 16.5, 14, 14), t.primary);

    const CardLayout layout = measureCard(width(), title_, subtitle_);

    painter.setFont(uiFont(12, QFont::DemiBold));
    painter.setPen(t.textPrimary);
    qreal titleY = layout.titleY;
    for (const QString &line : layout.titleLines) {
      painter.drawText(QRectF(11, titleY, width() - 30, layout.titleLineHeight),
                       Qt::AlignLeft | Qt::AlignTop, line);
      titleY += layout.titleLineHeight;
    }

    painter.setFont(uiFont(10));
    painter.setPen(t.textTertiary);
    qreal subtitleY = layout.subtitleY;
    for (const QString &line : layout.bodyLines) {
      painter.drawText(QRectF(11, subtitleY, width() - 34, layout.bodyLineHeight),
                       Qt::AlignLeft | Qt::AlignTop, line);
      subtitleY += layout.bodyLineHeight;
    }

    paintIcon(painter, QStringLiteral("arrow-right"), QRectF(width() - 19, 9, 10, 10),
              t.alpha(t.textTertiary, 0.35));
  }

private:
  void animateTo(qreal target)
  {
    if (!animation_) {
      animation_ = new QVariantAnimation(this);
      animation_->setDuration(150);
      animation_->setEasingCurve(QEasingCurve::OutCubic);
      connect(animation_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        hover_ = value.toReal();
        update();
      });
    }
    animation_->stop();
    animation_->setStartValue(hover_);
    animation_->setEndValue(target);
    animation_->start();
  }

  QString icon_;
  QString title_;
  QString subtitle_;
  QString prompt_;
  qreal hover_ = 0;
  QVariantAnimation *animation_ = nullptr;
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
  // composer.js line 75: the same hint under the home composer.
  hintLabel_ = new QLabel(inner_);
  hintLabel_->setAlignment(Qt::AlignCenter);
  hintLabel_->setFont(uiFont(11));
  QPalette hintPalette;
  hintPalette.setColor(QPalette::WindowText, theme().textMuted);
  hintLabel_->setPalette(hintPalette);
  column->addSpacing(6);
  column->addWidget(hintLabel_);
  column->addSpacing(15);

  auto *gridHost = new QWidget(inner_);
  suggestionsHost_ = gridHost;
  auto *grid = new QGridLayout(gridHost);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setSpacing(8);
  struct Entry { QString icon; QString title; QString subtitle; QString prompt; };
  // app.js SUGGESTIONS, verbatim titles and prompts.
  const QVector<Entry> entries{
      {QStringLiteral("sparkles"), QStringLiteral("Explain this codebase"),
       QStringLiteral("Give me a guided tour of this project. What are the main modules, how do they fit together, and where should I start reading?"),
       QStringLiteral("Give me a guided tour of this project. What are the main modules, how do they fit together, and where should I start reading?")},
      {QStringLiteral("alert"), QStringLiteral("Find and fix a bug"),
       QStringLiteral("Look through the project for a likely bug or rough edge, explain the root cause, and make a focused fix with a diff."),
       QStringLiteral("Look through the project for a likely bug or rough edge, explain the root cause, and make a focused fix with a diff.")},
      {QStringLiteral("code"), QStringLiteral("Add a feature"),
       QStringLiteral("Add a small, useful feature to this project. Keep the change focused, follow the existing style, and explain what you changed."),
       QStringLiteral("Add a small, useful feature to this project. Keep the change focused, follow the existing style, and explain what you changed.")},
      {QStringLiteral("list"), QStringLiteral("Review my changes"),
       QStringLiteral("Review the current working tree. Summarise the changes, flag risks, and suggest concrete improvements."),
       QStringLiteral("Review the current working tree. Summarise the changes, flag risks, and suggest concrete improvements.")},
  };
  for (int i = 0; i < entries.size(); ++i) {
    const Entry &entry = entries[i];
    auto *card = new SuggestionCard(entry.icon, entry.title, entry.subtitle, entry.prompt, gridHost);
    connect(card, &QAbstractButton::clicked, this, [this, card] {
      composer_->setText(card->prompt());
      composer_->focusInput();
    });
    suggestions_.append(card);
    grid->addWidget(card, 0, i);
  }
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
    for (QWidget *widget : suggestions_) {
      auto *card = static_cast<SuggestionCard *>(widget);
      card->updateGeometry();
    }
    if (suggestionsHost_ && suggestionsHost_->layout())
      suggestionsHost_->layout()->activate();
  });
  column->addWidget(gridHost);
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
  setSendKey(sendKey_);
  connect(&BackgroundStore::instance(), &BackgroundStore::changed, this,
          [this] { refreshBackground(); });
  refreshBackground();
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
  for (QWidget *widget : suggestions_) static_cast<SuggestionCard *>(widget)->setCompact(compact);
  if (suggestionsHost_ && suggestionsHost_->layout())
    suggestionsHost_->layout()->activate();
  updateHint();
}

void HomeView::setSendKey(const QString &sendKey)
{
  sendKey_ = sendKey;
  updateHint();
}

void HomeView::updateHint()
{
  if (!hintLabel_) return;
  const QString how = sendKey_ == QStringLiteral("mod-enter")
      ? QStringLiteral("Ctrl+Enter to send")
      : QStringLiteral("Enter to send");
  // composer.js: the kbd send hint hides in the compact (task) composer.
  hintLabel_->setText(compact_
                          ? QStringLiteral("LazyCode can make mistakes. Review diffs before shipping.")
                          : QStringLiteral("LazyCode can make mistakes. Review diffs before shipping.  ·  ")
                                + how);
}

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
  if (suggestionsHost_) suggestionsHost_->setVisible(!focused);
  if (composer_) composer_->setBackdropActive(active || backdrop::active());
  if (auto *project = static_cast<MetaLink *>(metaProject_)) project->setOverImage(active);
  if (auto *model = static_cast<MetaLink *>(metaModel_)) model->setOverImage(active);
  if (metaSeparator_) {
    QPalette palette = metaSeparator_->palette();
    palette.setColor(QPalette::WindowText,
                     active ? QColor(255, 255, 255, 170) : theme().textMuted);
    metaSeparator_->setPalette(palette);
  }
  if (hintLabel_) {
    QPalette palette = hintLabel_->palette();
    palette.setColor(QPalette::WindowText,
                     active ? QColor(255, 255, 255, 190) : theme().textMuted);
    hintLabel_->setPalette(palette);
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

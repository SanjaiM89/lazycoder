#include "ui/usageoverlay.h"
#include "ui/glass_surfaces.h"

#include "core/tokens.h"

#include "ui/icons.h"
#include "ui/widgets.h"
#include "ui/glasscontextmenu.h"

#include <QAction>
#include <QDateTime>
#include <QFontMetrics>
#include <QHash>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace lazycoder {

namespace {

struct ProviderInfo {
  QString kind;
  QString label;
  QColor color;
};

const QVector<ProviderInfo> &providers()
{
  static const QVector<ProviderInfo> list{
      {QStringLiteral("lazycoder"), QStringLiteral("LazyCode"), QColor(QStringLiteral("#4d9c61"))},
      {QStringLiteral("claude"), QStringLiteral("Claude Code"), QColor(QStringLiteral("#d97757"))},
      {QStringLiteral("opencode"), QStringLiteral("OpenCode"), QColor(QStringLiteral("#5b9bbd"))},
      {QStringLiteral("antigravity"), QStringLiteral("Antigravity"), QColor(QStringLiteral("#8c7bd1"))},
      {QStringLiteral("codex"), QStringLiteral("Codex"), QColor(QStringLiteral("#2fa37a"))},
  };
  return list;
}

ProviderInfo providerInfo(const QString &kind)
{
  for (const ProviderInfo &entry : providers()) {
    if (entry.kind == kind) return entry;
  }
  // usage.js providerMeta: unknown kinds keep their name in grey.
  return ProviderInfo{kind, kind, QColor(QStringLiteral("#8a8a8a"))};
}

QString formatCost(double usd)
{
  if (usd > 0 && usd < 0.01) return QStringLiteral("$%1").arg(usd, 0, 'f', 4);
  return QStringLiteral("$%1").arg(usd, 0, 'f', 2);
}

QString formatPercent(double value)
{
  const double n = value > 0 ? value : 0;
  if (n > 0 && n < 0.001) return QStringLiteral("<0.1%");
  return QStringLiteral("%1%").arg(n * 100.0, 0, 'f', n >= 0.1 ? 0 : 1);
}

double niceCeil(double value)
{
  if (value <= 0) return 1;
  const double exponent = std::pow(10.0, std::floor(std::log10(value)));
  for (double step : {1.0, 2.0, 2.5, 5.0, 10.0}) {
    if (value <= step * exponent) return step * exponent;
  }
  return 10 * exponent;
}

QString hourLabel(qint64 ms)
{
  const QTime time = QDateTime::fromMSecsSinceEpoch(ms).time();
  const int hour = time.hour();
  const int h12 = hour % 12 == 0 ? 12 : hour % 12;
  return QStringLiteral("%1 %2").arg(h12).arg(hour < 12 ? QStringLiteral("AM") : QStringLiteral("PM"));
}

QString dayLabel(qint64 ms)
{
  return QDateTime::fromMSecsSinceEpoch(ms).date().toString(QStringLiteral("MMM d"));
}

QString resetLabel(qint64 resetAtMs)
{
  if (resetAtMs <= 0) return QString();
  const qint64 remaining = resetAtMs - QDateTime::currentMSecsSinceEpoch();
  if (remaining <= 0) return QStringLiteral("Resetting soon");
  const qint64 minutes = (remaining + 59999) / 60000;
  if (minutes < 60) return QStringLiteral("Resets in %1m").arg(minutes);
  const qint64 hours = minutes / 60;
  if (hours < 24) {
    const qint64 mins = minutes % 60;
    return mins > 0 ? QStringLiteral("Resets in %1h %2m").arg(hours).arg(mins)
                    : QStringLiteral("Resets in %1h").arg(hours);
  }
  return QStringLiteral("Resets %1")
      .arg(QDateTime::fromMSecsSinceEpoch(resetAtMs).toString(QStringLiteral("MMM d, h:mm AP")));
}

QString rangeLabelForDays(int days)
{
  if (days <= 1) return QStringLiteral("past 24h");
  return QStringLiteral("past %1 days").arg(days);
}

QLabel *makeLabel(const QString &text, double size, const QColor &color, QWidget *parent,
                  QFont::Weight weight = QFont::Normal)
{
  auto *label = new QLabel(text, parent);
  label->setFont(uiFont(size, weight));
  QPalette palette;
  palette.setColor(QPalette::WindowText, color);
  label->setPalette(palette);
  return label;
}

QLabel *makeCapsLabel(const QString &text, double size, const QColor &color, QWidget *parent)
{
  QLabel *label = makeLabel(text, size, color, parent, QFont::DemiBold);
  QFont font = label->font();
  font.setLetterSpacing(QFont::AbsoluteSpacing, 0.7);
  label->setFont(font);
  return label;
}

QLabel *makeDot(const QString &kind, QWidget *parent)
{
  auto *dot = new QLabel(QStringLiteral("\u25CF"), parent);
  dot->setFont(uiFont(10));
  QPalette palette;
  palette.setColor(QPalette::WindowText, providerInfo(kind).color);
  dot->setPalette(palette);
  return dot;
}

void clearLayout(QLayout *layout)
{
  while (QLayoutItem *item = layout->takeAt(0)) {
    if (QLayout *child = item->layout()) clearLayout(child);
    if (QWidget *widget = item->widget()) {
      widget->hide();
      widget->deleteLater();
    }
    delete item;
  }
}

const UsageSource *sourceFor(const UsageSummary &summary, const QString &kind)
{
  for (const UsageSource &source : summary.sources) {
    if (source.kind == kind) return &source;
  }
  return nullptr;
}

QString sourceLabel(const UsageSource &source)
{
  if (!source.label.isEmpty()) return source.label;
  return providerInfo(source.kind).label;
}

class UsageGlyphTile : public QWidget {
public:
  explicit UsageGlyphTile(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedSize(38, 38);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QColor tone = t.violet;
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor bg = tone;
    bg.setAlphaF(t.dark ? 0.15 : 0.11);
    QColor border = tone;
    border.setAlphaF(t.dark ? 0.30 : 0.24);
    p.setPen(QPen(border, 1));
    p.setBrush(bg);
    p.drawRoundedRect(r, width() * 0.28, width() * 0.28);
    const qreal iconSize = width() * 0.5;
    paintIcon(p, QStringLiteral("grid"),
              QRectF((width() - iconSize) / 2.0, (height() - iconSize) / 2.0, iconSize, iconSize),
              tone, 1.8);
  }
};

class UsageHairline : public QWidget {
public:
  explicit UsageHairline(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(1);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setPen(Qt::NoPen);
    p.setBrush(theme().borderTertiary);
    p.drawRect(rect());
  }
};

} // namespace

// ----------------------------------------------------------------- UsageChart
namespace {
constexpr qreal kChartLeft = 44;
constexpr qreal kChartRight = 6;
constexpr qreal kChartTop = 8;
constexpr qreal kChartBottom = 20;
} // namespace

UsageChart::UsageChart(QWidget *parent) : QWidget(parent)
{
  setMinimumHeight(180);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  setFixedHeight(220);
  setMouseTracking(true);
  repaintOnThemeChange(this);
}

void UsageChart::setData(const QStringList &labels, const QVector<Series> &series)
{
  labels_ = labels;
  series_ = series;
  if (hoverIndex_ >= labels_.size()) hoverIndex_ = -1;
  QToolTip::hideText();
  update();
}

void UsageChart::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const qreal width = this->width();
  const qreal height = this->height();
  const qreal left = kChartLeft;
  const qreal right = kChartRight;
  const qreal top = kChartTop;
  const qreal bottom = kChartBottom;
  const qreal innerW = width - left - right;
  const qreal innerH = height - top - bottom;
  const auto fmt = [this](double value) {
    return costMode_ ? formatCost(value) : formatTokens(qint64(value));
  };

  double peak = 0;
  for (const Series &series : series_) {
    for (double value : series.values) peak = qMax(peak, value);
  }
  const double max = niceCeil(peak);
  const int count = int(labels_.size());
  auto xAt = [&](int index) {
    return left + (count <= 1 ? 0 : (double(index) / double(count - 1)) * innerW);
  };
  auto yAt = [&](double value) { return top + (1 - value / max) * innerH; };

  painter.setFont(uiFont(10));
  for (int g = 0; g <= 4; ++g) {
    const double fraction = g / 4.0;
    const qreal y = yAt(max * fraction);
    if (g == 0) painter.setPen(QPen(t.alpha(t.border, 0.9), 1));
    else painter.setPen(QPen(t.alpha(t.border, 0.55), 1, Qt::DashLine));
    painter.drawLine(QPointF(left, y), QPointF(width - right, y));
    if (g % 2 == 0) {
      painter.setPen(t.textMuted);
      painter.drawText(QRectF(0, y - 8, left - 6, 16), Qt::AlignVCenter | Qt::AlignRight,
                       fmt(max * fraction));
    }
  }

  const int step = qMax(1, int(std::ceil(double(count) / 7.0)));
  painter.setPen(t.textMuted);
  for (int i = 0; i < count; ++i) {
    if (i % step != 0 && i != count - 1) continue;
    const qreal x = xAt(i);
    painter.setPen(QPen(t.alpha(t.border, 0.8), 1));
    painter.drawLine(QPointF(x, top + innerH), QPointF(x, top + innerH + 3));
    painter.setPen(t.textMuted);
    QRectF labelRect(x - 22, height - 15, 44, 13);
    // Keep the final tick fully inside the widget instead of letting its
    // centered label spill past the right edge.
    if (i == count - 1 && count > 1) labelRect.moveRight(width - 2);
    painter.drawText(labelRect, Qt::AlignCenter, labels_[i]);
  }

  if (hoverIndex_ >= 0 && hoverIndex_ < count) {
    const qreal hx = xAt(hoverIndex_);
    const qreal half = count > 1 ? (innerW / double(count - 1)) * 0.5 : innerW * 0.5;
    const qreal x0 = qMax(left, hx - half);
    const qreal x1 = qMin(width - right, hx + half);
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.alpha(t.textPrimary, 0.04));
    painter.drawRect(QRectF(x0, top, qMax<qreal>(1, x1 - x0), innerH));
  }

  bool hasData = false;
  const double fillAlpha = series_.size() > 1 ? 0.13 : 0.26;
  for (const Series &series : series_) {
    if (series.values.isEmpty()) continue;
    QPainterPath line;
    for (int i = 0; i < series.values.size(); ++i) {
      const double value = series.values[i];
      if (value > 0) hasData = true;
      const QPointF point(xAt(i), yAt(value));
      if (i == 0) line.moveTo(point);
      else line.lineTo(point);
    }
    QPainterPath area = line;
    area.lineTo(xAt(series.values.size() - 1), top + innerH);
    area.lineTo(xAt(0), top + innerH);
    area.closeSubpath();

    QColor base = series.color;
    QLinearGradient gradient(0, top, 0, top + innerH);
    QColor topColor = base;
    topColor.setAlphaF(fillAlpha);
    QColor bottomColor = base;
    bottomColor.setAlphaF(0.0);
    gradient.setColorAt(0, topColor);
    gradient.setColorAt(1, bottomColor);
    painter.setPen(Qt::NoPen);
    painter.setBrush(gradient);
    painter.drawPath(area);

    QPen stroke(base, 2.0);
    stroke.setJoinStyle(Qt::RoundJoin);
    stroke.setCapStyle(Qt::RoundCap);
    painter.setPen(stroke);
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(line);

    if (count <= 14) {
      for (int i = 0; i < series.values.size(); ++i) {
        if (series.values[i] <= 0) continue;
        const QPointF point(xAt(i), yAt(series.values[i]));
        painter.setPen(QPen(t.bgElevated, 1.4));
        painter.setBrush(base);
        painter.drawEllipse(point, 2.4, 2.4);
      }
    }
    const int last = series.values.size() - 1;
    if (last >= 0 && series.values[last] > 0) {
      const QPointF endPoint(xAt(last), yAt(series.values[last]));
      painter.setPen(QPen(t.bgElevated, 1.6));
      painter.setBrush(base);
      painter.drawEllipse(endPoint, 3.0, 3.0);
    }
  }

  if (!hasData) {
    painter.setPen(t.textMuted);
    painter.setFont(uiFont(10.5));
    painter.drawText(QRectF(left, top, innerW, innerH), Qt::AlignCenter,
                     QStringLiteral("No usage recorded in this window"));
  }

  // Hover guide (T3 UsageProviderChart): vertical line at the snapped
  // bucket plus a dot on each series at that bucket's value.
  if (hoverIndex_ >= 0 && hoverIndex_ < count) {
    const qreal hx = xAt(hoverIndex_);
    painter.setPen(QPen(t.alpha(t.textMuted, 0.55), 1));
    painter.drawLine(QPointF(hx, top), QPointF(hx, top + innerH));
    for (const Series &series : series_) {
      if (hoverIndex_ >= series.values.size()) continue;
      const QPointF point(hx, yAt(series.values[hoverIndex_]));
      painter.setPen(QPen(t.bgElevated, 1.6));
      painter.setBrush(series.color);
      painter.drawEllipse(point, 3.4, 3.4);
    }
  }
}

QString UsageChart::hoverTipText(int index) const
{
  if (index < 0 || index >= labels_.size()) return {};
  const Theme &t = theme();
  const auto fmt = [this](double value) {
    return costMode_ ? formatCost(value) : formatTokens(qint64(value));
  };
  QString rows;
  double total = 0;
  for (const Series &series : series_) {
    const double value = index < series.values.size() ? series.values[index] : 0;
    total += value;
    rows += QStringLiteral("<tr><td><span style=\"color:%1\">&#9679;</span></td>"
                           "<td style=\"color:%2\">%3</td>"
                           "<td align=\"right\" style=\"color:%4\">%5</td></tr>")
                .arg(series.color.name(), t.textMuted.name(),
                     series.name.toHtmlEscaped(), t.textPrimary.name(), fmt(value));
  }
  return QStringLiteral(
             "<div style=\"color:%1\">%2</div>"
             "<table cellspacing=\"3\" cellpadding=\"0\">%3"
             "<tr><td></td><td style=\"color:%1\">Total</td>"
             "<td align=\"right\"><b>%4</b></td></tr></table>")
      .arg(t.textMuted.name(), labels_.at(index).toHtmlEscaped(), rows, fmt(total));
}

void UsageChart::mouseMoveEvent(QMouseEvent *event)
{
  QWidget::mouseMoveEvent(event);
  const int count = int(labels_.size());
  if (count <= 0) return;
  const qreal innerW = width() - kChartLeft - kChartRight;
  const qreal fraction =
      innerW > 0 ? qBound(0.0, (event->position().x() - kChartLeft) / innerW, 1.0) : 0;
  const int index = qBound(0, int(std::round(fraction * (count - 1))), count - 1);
  if (index != hoverIndex_) {
    hoverIndex_ = index;
    update();
  }
  // T3 placement: beside the cursor, flipping at the plot edges.
  const int tipW = 215;
  const int tipH = 36 + int(series_.size()) * 21;
  const QPoint pos = event->position().toPoint();
  int tx = pos.x() + 14;
  if (tx + tipW > width()) tx = pos.x() - tipW - 4;
  int ty = pos.y() + 14;
  if (ty + tipH > height()) ty = pos.y() - tipH - 4;
  tx = qBound(0, tx, qMax(0, width() - tipW));
  ty = qBound(0, ty, qMax(0, height() - tipH));
  QToolTip::showText(mapToGlobal(QPoint(tx, ty)), hoverTipText(index), this);
}

void UsageChart::leaveEvent(QEvent *event)
{
  QWidget::leaveEvent(event);
  hoverIndex_ = -1;
  QToolTip::hideText();
  update();
}

// ------------------------------------------------------------------- ShareBar
ShareBar::ShareBar(QWidget *parent) : QWidget(parent)
{
  setFixedHeight(8);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  repaintOnThemeChange(this);
}

void ShareBar::setSegments(const QVector<QPair<QColor, double>> &segments)
{
  segments_ = segments;
  update();
}

void ShareBar::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const qreal radius = height() / 2.0;
  double total = 0;
  for (const auto &segment : segments_) total += segment.second;
  if (total <= 0) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.fillTertiary);
    painter.drawRoundedRect(QRectF(rect()), radius, radius);
    return;
  }
  painter.setPen(Qt::NoPen);
  painter.setBrush(t.fillTertiary);
  painter.drawRoundedRect(QRectF(rect()), radius, radius);

  QPainterPath clip;
  clip.addRoundedRect(QRectF(rect()), radius, radius);
  painter.setClipPath(clip);
  qreal x = 0;
  for (const auto &segment : segments_) {
    if (segment.second <= 0) continue;
    const qreal width = (segment.second / total) * this->width();
    painter.setBrush(segment.first);
    painter.drawRect(QRectF(x, 0, width, height()));
    x += width;
  }
  painter.setClipping(false);
}

// ---------------------------------------------------------------- SurfacePanel
SurfacePanel::SurfacePanel(QWidget *parent) : QWidget(parent)
{
  repaintOnThemeChange(this);
}

void SurfacePanel::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  if (backdrop::surface(this, painter, bounds, 10, backdrop::Level::Card)) return;
  painter.setPen(QPen(theme().borderTertiary, 1));
  painter.setBrush(theme().bgSubtle);
  painter.drawRoundedRect(bounds, 10, 10);
}

// --------------------------------------------------------------- UsageOverlay
UsageOverlay::UsageOverlay(QWidget *parent) : QWidget(parent)
{
  setFocusPolicy(Qt::StrongFocus);
  repaintOnThemeChange(this);

  card_ = new QWidget(this);
  auto *outer = new QVBoxLayout(card_);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  // ---- header
  auto *headerHost = new QWidget(card_);
  auto *header = new QHBoxLayout(headerHost);
  header->setContentsMargins(22, 18, 16, 14);
  header->setSpacing(12);
  header->addWidget(new UsageGlyphTile(headerHost), 0, Qt::AlignVCenter);

  auto *titles = new QWidget(headerHost);
  auto *titlesLayout = new QVBoxLayout(titles);
  titlesLayout->setContentsMargins(0, 0, 0, 0);
  titlesLayout->setSpacing(2);
  titlesLayout->addWidget(makeLabel(QStringLiteral("Usage"), 16, theme().textPrimary, titles,
                                    QFont::DemiBold));
  titlesLayout->addWidget(makeLabel(QStringLiteral("Tokens and estimated API cost across your sessions"),
                                    11.5, theme().textTertiary, titles));
  header->addWidget(titles, 1);

  auto *spinnerSlot = new QWidget(headerHost);
  spinnerSlot->setFixedSize(16, 16);
  auto *spinnerLayout = new QVBoxLayout(spinnerSlot);
  spinnerLayout->setContentsMargins(0, 0, 0, 0);
  spinner_ = new Spinner(Spinner::Size::Sm, spinnerSlot);
  spinner_->setColor(theme().textTertiary);
  spinnerLayout->addWidget(spinner_);
  spinner_->hide();
  header->addWidget(spinnerSlot, 0, Qt::AlignVCenter);
  statusLabel_ = makeLabel(QString(), 10.5, theme().textTertiary, headerHost);
  statusLabel_->setObjectName(QStringLiteral("usageStatusLabel"));
  statusLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  statusLabel_->setMinimumWidth(136);
  header->addWidget(statusLabel_, 0, Qt::AlignVCenter);

  auto *refresh = new IconButton(QStringLiteral("refresh"), 14, headerHost);
  refresh->setObjectName(QStringLiteral("usageRefreshButton"));
  refresh->setAccessibleName(QStringLiteral("Refresh usage"));
  refresh->setToolTip(QStringLiteral("Refresh usage"));
  refresh->setFixedSize(30, 30);
  refresh->setRadius(8);
  connect(refresh, &QAbstractButton::clicked, this, [this] {
    loading_ = true;
    updateStatus();
    emit refreshRequested(days_);
  });
  header->addWidget(refresh, 0, Qt::AlignVCenter);

  auto *close = new IconButton(QStringLiteral("close"), 14, headerHost);
  close->setObjectName(QStringLiteral("usageCloseButton"));
  close->setAccessibleName(QStringLiteral("Close usage"));
  close->setFixedSize(30, 30);
  close->setRadius(8);
  connect(close, &QAbstractButton::clicked, this, &UsageOverlay::closed);
  header->addWidget(close, 0, Qt::AlignVCenter);
  outer->addWidget(headerHost);
  outer->addWidget(new UsageHairline(card_));

  // ---- controls
  auto *controlsHost = new QWidget(card_);
  auto *controls = new QHBoxLayout(controlsHost);
  controls->setContentsMargins(22, 14, 22, 12);
  controls->setSpacing(8);
  range_ = new SegmentedControl({QStringLiteral("Past 24h"), QStringLiteral("7 days"),
                                 QStringLiteral("30 days"), QStringLiteral("90 days")}, controlsHost);
  range_->onChanged = [this](int index) {
    days_ = index == 0 ? 1 : index == 1 ? 7 : index == 2 ? 30 : 90;
    emit rangeChanged(days_);
    rebuild();
  };
  controls->addWidget(range_);
  metricControl_ = new SegmentedControl({QStringLiteral("Tokens"), QStringLiteral("Cost")}, controlsHost);
  metricControl_->onChanged = [this](int index) {
    metricId_ = index == 0 ? QStringLiteral("tokens") : QStringLiteral("cost");
    rebuild();
  };
  controls->addWidget(metricControl_);
  controls->addStretch(1);
  filterButton_ = new PillButton(QStringLiteral("All providers"), QStringLiteral("chevron-down"), controlsHost);
  connect(filterButton_, &QAbstractButton::clicked, this, &UsageOverlay::openFilterMenu);
  controls->addWidget(filterButton_);
  outer->addWidget(controlsHost);

  // ---- scrollable body
  scroll_ = new ScrollArea(card_);
  scroll_->setBackgroundRole(false);
  scroll_->setWidgetResizable(true);
  scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  body_ = new QWidget;
  bodyLayout_ = new QVBoxLayout(body_);
  bodyLayout_->setContentsMargins(22, 2, 22, 18);
  bodyLayout_->setSpacing(14);
  bodyLayout_->addStretch(1);
  scroll_->setWidget(body_);
  // QScrollArea::setWidget() re-enables autoFillBackground on the host; keep
  // it transparent so the overlay's glass card shows through.
  body_->setAutoFillBackground(false);
  outer->addWidget(scroll_, 1);

  updateStatus();
  rebuild();
}

void UsageOverlay::setLoading(bool loading)
{
  loading_ = loading;
  updateStatus();
  if (range_) range_->setEnabled(true); // generation-guarded upstream; staying responsive matters more
}

void UsageOverlay::setSummary(const UsageSummary &summary)
{
  summary_ = summary;
  updateStatus();
  rebuild();
}

void UsageOverlay::setLimitInfo(const ProviderLimitInfo &info)
{
  limits_.insert(info.provider, info);
  rebuild();
}

void UsageOverlay::setLimitsPending(bool pending)
{
  if (limitsPending_ == pending) return;
  limitsPending_ = pending;
  rebuild();
}

void UsageOverlay::updateStatus()
{
  int pending = 0;
  for (const UsageSource &source : summary_.sources) {
    if (source.pending) ++pending;
  }
  const bool busy = loading_ || pending > 0;
  if (spinner_) {
    spinner_->setVisible(busy);
    if (busy) spinner_->start();
    else spinner_->stop();
  }
  if (!statusLabel_) return;
  if (pending > 0) {
    statusLabel_->setText(pending == 1 ? QStringLiteral("Scanning 1 provider\u2026")
                                       : QStringLiteral("Scanning %1 providers\u2026").arg(pending));
  } else if (loading_) {
    statusLabel_->setText(QStringLiteral("Refreshing\u2026"));
  } else if (summary_.to > 0 || !summary_.sources.isEmpty()) {
    statusLabel_->setText(QStringLiteral("Updated just now"));
  } else {
    statusLabel_->setText(QStringLiteral("Ready"));
  }
}

QRectF UsageOverlay::cardRect() const
{
  const qreal width = qMin<qreal>(880, this->width() - 72);
  const qreal height = qMin<qreal>(qMax<qreal>(220, this->height() - 56),
                                   qMax<qreal>(220, preferredHeight_));
  return QRectF((this->width() - width) / 2.0, (this->height() - height) / 2.0, width, height);
}

void UsageOverlay::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  card_->setGeometry(cardRect().toRect());
  update();
}

void UsageOverlay::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  painter.fillRect(rect(), QColor(0, 0, 0, t.dark ? 150 : 70));
  if (backdrop::surface(this, painter, cardRect(), 12, backdrop::Level::Popup)) return;
  painter.setPen(QPen(t.border, 1));
  painter.setBrush(t.bgLayout);
  painter.drawRoundedRect(cardRect(), 12, 12);
}

void UsageOverlay::openFilterMenu()
{
  QVector<GlassMenuItem> items;
  GlassMenuItem allItem;
  allItem.label = QStringLiteral("All providers");
  allItem.shortcut = filterId_ == QStringLiteral("all") ? QStringLiteral("\u2713") : QString();
  allItem.onSelect = [this] {
    filterId_ = QStringLiteral("all");
    filterButton_->setText(QStringLiteral("All providers"));
    rebuild();
  };
  items << allItem << GlassMenuItem::separator();
  const QVector<ProviderInfo> list = providers();
  for (const ProviderInfo &info : list) {
    GlassMenuItem item;
    item.label = info.label;
    item.shortcut = filterId_ == info.kind ? QStringLiteral("\u2713") : QString();
    const QString kind = info.kind;
    const QString label = info.label;
    item.onSelect = [this, kind, label] {
      filterId_ = kind;
      filterButton_->setText(label);
      rebuild();
    };
    items << item;
  }
  showGlassMenu(this, items,
                filterButton_->mapToGlobal(QPoint(0, filterButton_->height() + 4)),
                QStringLiteral("Providers"));
}

void UsageOverlay::rebuild()
{
  const int savedScroll = scroll_ ? scroll_->verticalScrollBar()->value() : 0;
  clearLayout(bodyLayout_);

  // Data comes from UsageService (real per-message usage + local tools);
  // nothing is estimated here any more.
  const UsageSummary &data = summary_;
  const bool hourly = data.resolution == QStringLiteral("hour");

  struct Split {
    qint64 input = 0, cacheRead = 0, cacheWrite = 0, output = 0, tokens = 0;
    int sessions = 0;
    double cost = 0;
    bool costKnown = false;
    bool costUnknown = false;
  };
  Split totals;
  totals.input = data.totals.input;
  totals.cacheRead = data.totals.cacheRead;
  totals.cacheWrite = data.totals.cacheWrite;
  totals.output = data.totals.output;
  totals.tokens = data.totals.tokens;
  totals.sessions = data.totals.sessions;
  totals.cost = data.totals.costUsd;

  QHash<QString, Split> byProvider;
  for (const UsageProviderRow &row : data.providers) {
    Split split;
    split.sessions = row.sessions;
    split.tokens = row.tokens;
    split.cost = row.costUsd;
    split.costKnown = row.costKnown;
    split.costUnknown = row.costUnknown;
    byProvider.insert(row.kind, split);
  }

  QStringList pendingLabels;
  for (const UsageSource &source : data.sources) {
    if (source.pending) pendingLabels.append(sourceLabel(source));
  }

  QVector<qint64> bucketStart;
  QHash<QString, QVector<qint64>> seriesValues;
  QHash<QString, QVector<double>> seriesCosts;
  for (const UsageSeriesBucket &bucket : data.series) {
    bucketStart.append(bucket.start);
    for (auto it = bucket.values.constBegin(); it != bucket.values.constEnd(); ++it) {
      QVector<qint64> &values = seriesValues[it.key()];
      if (values.size() < bucketStart.size()) values.resize(bucketStart.size());
      values[bucketStart.size() - 1] = it.value();
    }
    for (auto it = bucket.costs.constBegin(); it != bucket.costs.constEnd(); ++it) {
      QVector<double> &costs = seriesCosts[it.key()];
      if (costs.size() < bucketStart.size()) costs.resize(bucketStart.size());
      costs[bucketStart.size() - 1] = it.value();
    }
  }
  for (auto it = seriesValues.begin(); it != seriesValues.end(); ++it) {
    it->resize(bucketStart.size());
  }
  for (auto it = seriesCosts.begin(); it != seriesCosts.end(); ++it) {
    it->resize(bucketStart.size());
  }

  const bool showCost = metricId_ == QStringLiteral("cost");
  const QString metricLabel = showCost ? QStringLiteral("cost") : QStringLiteral("tokens");

  QStringList bucketLabels;
  for (qint64 start : bucketStart) bucketLabels << (hourly ? hourLabel(start) : dayLabel(start));

  QVector<ProviderInfo> shown;
  if (filterId_ == QStringLiteral("all")) shown = providers();
  else shown.append(providerInfo(filterId_));

  // ---- summary + chart
  auto *grid = new QHBoxLayout;
  grid->setSpacing(16);

  auto *summary = new SurfacePanel(body_);
  auto *summaryLayout = new QVBoxLayout(summary);
  summaryLayout->setContentsMargins(18, 16, 18, 16);
  summaryLayout->setSpacing(6);
  summaryLayout->addWidget(makeCapsLabel(showCost ? QStringLiteral("TOTAL COST")
                                                  : QStringLiteral("TOTAL PROCESSED"),
                                         8.5, theme().textTertiary, summary));
  const QString figure = showCost
      ? (data.totals.costKnown
             ? formatCost(totals.cost) + (data.totals.costUnknown ? QStringLiteral("*") : QString())
             : QStringLiteral("\u2014"))
      : formatTokens(totals.tokens);
  summaryLayout->addWidget(makeLabel(figure, 30, theme().textPrimary, summary, QFont::DemiBold));
  const QString sessionsText = QStringLiteral("%1 %2").arg(totals.sessions)
                                   .arg(totals.sessions == 1 ? QStringLiteral("session")
                                                             : QStringLiteral("sessions"));
  QString summarySub;
  if (totals.tokens == 0 && totals.sessions == 0) {
    summarySub = sessionsText;
  } else if (showCost) {
    if (!data.totals.costKnown && totals.tokens > 0)
      summarySub = QStringLiteral("%1 \u00b7 pricing unavailable").arg(sessionsText);
    else if (data.totals.costKnown && data.totals.costUnknown)
      summarySub = QStringLiteral("%1 \u00b7 some models unpriced").arg(sessionsText);
    else
      summarySub = QStringLiteral("%1 \u00b7 API credits estimate").arg(sessionsText);
  } else {
    if (data.totals.costKnown)
      summarySub = QStringLiteral("%1 \u00b7 %2 API credits estimate")
                       .arg(sessionsText,
                            formatCost(totals.cost)
                                + (data.totals.costUnknown ? QStringLiteral("*") : QString()));
    else if (data.totals.costUnknown)
      summarySub = QStringLiteral("%1 \u00b7 pricing unavailable").arg(sessionsText);
    else
      summarySub = sessionsText;
  }
  auto *summarySubLabel = makeLabel(summarySub, 9.5, theme().textMuted, summary);
  summarySubLabel->setContentsMargins(0, 0, 0, 4);
  summaryLayout->addWidget(summarySubLabel);

  int shownRows = 0;
  for (const ProviderInfo &info : shown) {
    const Split split = byProvider.value(info.kind);
    const UsageSource *source = sourceFor(data, info.kind);
    const bool pending = source && source->pending;
    const QString note = source ? source->note : QString();
    auto *row = new QWidget(summary);
    auto *rowLayout = new QVBoxLayout(row);
    rowLayout->setContentsMargins(0, 5, 0, 0);
    rowLayout->setSpacing(2);

    auto *top = new QHBoxLayout;
    top->setSpacing(6);
    top->addWidget(makeDot(info.kind, row));
    top->addWidget(makeLabel(info.label, 11.5, theme().textPrimary, row, QFont::Medium));
    if (!pending) {
      top->addWidget(makeLabel(QStringLiteral("%1 %2").arg(split.sessions)
                                   .arg(split.sessions == 1 ? QStringLiteral("session")
                                                            : QStringLiteral("sessions")),
                               9, theme().textMuted, row));
    }
    top->addStretch(1);
    const bool scanning = pending && split.sessions == 0 && split.tokens == 0;
    QString valueText;
    if (scanning) valueText = QStringLiteral("\u2014");
    else if (showCost)
      valueText = split.tokens > 0 && !split.costKnown
          ? QStringLiteral("\u2014")
          : formatCost(split.cost) + (split.costUnknown ? QStringLiteral("*") : QString());
    else
      valueText = formatTokens(split.tokens);
    top->addWidget(makeLabel(valueText, 11.5,
                             scanning ? theme().textTertiary : theme().textPrimary, row,
                             QFont::DemiBold));
    rowLayout->addLayout(top);

    QString sub;
    if (pending) {
      sub = scanning ? QStringLiteral("Scanning transcripts\u2026") : QStringLiteral("Refreshing\u2026");
    } else if (split.sessions == 0 && split.tokens == 0) {
      sub = note.isEmpty() ? QStringLiteral("No usage recorded") : note;
    } else if (showCost && !split.costKnown) {
      sub = QStringLiteral("%1 tokens \u00b7 pricing unavailable").arg(formatTokens(split.tokens));
    } else if (showCost && split.costUnknown) {
      const double share = totals.tokens > 0 ? double(split.tokens) / double(totals.tokens) : 0;
      sub = QStringLiteral("%1 of tokens \u00b7 some models unpriced").arg(formatPercent(share));
    } else {
      const double share = showCost ? (totals.cost > 0 ? split.cost / totals.cost : 0)
                                    : (totals.tokens > 0 ? double(split.tokens) / double(totals.tokens) : 0);
      const QString costText = formatCost(split.cost)
          + ((!showCost && split.costUnknown) ? QStringLiteral("*") : QString());
      sub = QStringLiteral("%1 of %2 \u00b7 %3").arg(formatPercent(share), metricLabel)
                .arg(showCost ? formatTokens(split.tokens) + QStringLiteral(" tokens")
                              : costText);
    }
    auto *subLabel = makeLabel(sub, 9, theme().textMuted, row);
    subLabel->setContentsMargins(14, 0, 0, 0);
    rowLayout->addWidget(subLabel);

    if (pending || split.tokens > 0) {
      auto *barHost = new QWidget(row);
      auto *barLayout = new QVBoxLayout(barHost);
      barLayout->setContentsMargins(14, 3, 0, 1);
      auto *bar = new ShareBar(barHost);
      bar->setFixedHeight(4);
      if (!pending && split.tokens > 0) {
        double share = showCost && split.costKnown && !split.costUnknown
            ? (totals.cost > 0 ? split.cost / totals.cost : 0)
            : (totals.tokens > 0 ? double(split.tokens) / double(totals.tokens) : 0);
        bar->setSegments({{info.color, qMax(0.0, share)}});
      }
      barLayout->addWidget(bar);
      rowLayout->addWidget(barHost);
    }
    summaryLayout->addWidget(row);
    ++shownRows;
  }
  if (shownRows == 0) {
    summaryLayout->addWidget(makeLabel(QStringLiteral("No usage recorded in this window yet."),
                                       10, theme().textMuted, summary));
  }
  summaryLayout->addStretch(1);
  summary->setFixedWidth(312);
  grid->addWidget(summary, 0, Qt::AlignTop);

  QVector<UsageChart::Series> series;
  for (const ProviderInfo &info : shown) {
    UsageChart::Series entry;
    entry.name = info.label;
    entry.color = info.color;
    if (showCost) {
      const QVector<double> costs = seriesCosts.value(info.kind);
      for (double value : costs) entry.values.append(value);
    } else {
      const QVector<qint64> values = seriesValues.value(info.kind);
      for (qint64 value : values) entry.values.append(double(value));
    }
    if (std::any_of(entry.values.begin(), entry.values.end(), [](double v) { return v > 0; })) {
      series.append(entry);
    }
  }

  auto *chartPanel = new SurfacePanel(body_);
  auto *chartLayout = new QVBoxLayout(chartPanel);
  chartLayout->setContentsMargins(16, 14, 16, 10);
  chartLayout->setSpacing(8);
  auto *chartHead = new QHBoxLayout;
  chartHead->setSpacing(8);
  const QString chartTitle = QStringLiteral("%1 %2")
                                 .arg(hourly ? QStringLiteral("Hourly") : QStringLiteral("Daily"),
                                      showCost ? QStringLiteral("API cost")
                                               : QStringLiteral("processed tokens"));
  chartHead->addWidget(makeLabel(chartTitle, 11.5, theme().textSecondary, chartPanel, QFont::DemiBold));
  chartHead->addStretch(1);
  if (!series.isEmpty())
    chartHead->addWidget(makeLabel(QStringLiteral("Hover for details"), 9, theme().textMuted, chartPanel));
  chartLayout->addLayout(chartHead);

  if (!series.isEmpty()) {
    auto *legend = new QHBoxLayout;
    legend->setSpacing(14);
    for (const UsageChart::Series &entry : series) {
      auto *item = new QWidget(chartPanel);
      auto *itemLayout = new QHBoxLayout(item);
      itemLayout->setContentsMargins(0, 0, 0, 0);
      itemLayout->setSpacing(5);
      auto *dot = new QLabel(QStringLiteral("\u25CF"), item);
      dot->setFont(uiFont(9));
      QPalette dotPalette;
      dotPalette.setColor(QPalette::WindowText, entry.color);
      dot->setPalette(dotPalette);
      itemLayout->addWidget(dot);
      itemLayout->addWidget(makeLabel(entry.name, 9.5, theme().textMuted, item));
      legend->addWidget(item);
    }
    legend->addStretch(1);
    chartLayout->addLayout(legend);
  }

  auto *chart = new UsageChart(chartPanel);
  chart->setCostMode(showCost);
  chart->setData(bucketLabels, series);
  chartLayout->addWidget(chart);
  grid->addWidget(chartPanel, 1);

  auto *gridHost = new QWidget(body_);
  grid->setContentsMargins(0, 0, 0, 0);
  gridHost->setLayout(grid);
  bodyLayout_->addWidget(gridHost);

  // ---- subscription limits
  {
    const QStringList order{QStringLiteral("claude"), QStringLiteral("antigravity"),
                            QStringLiteral("codex"), QStringLiteral("opencode")};
    QVector<ProviderLimitInfo> cards;
    for (const QString &provider : order) {
      const auto it = limits_.constFind(provider);
      if (it == limits_.constEnd() || it->pending || !it->usable()) continue;
      cards.append(*it);
    }
    if (cards.isEmpty() && limitsPending_) {
      auto *pendingPanel = new SurfacePanel(body_);
      auto *pendingLayout = new QHBoxLayout(pendingPanel);
      pendingLayout->setContentsMargins(16, 12, 16, 12);
      pendingLayout->setSpacing(9);
      auto *spinner = new Spinner(Spinner::Size::Sm, pendingPanel);
      spinner->setColor(theme().textTertiary);
      spinner->start();
      pendingLayout->addWidget(spinner);
      pendingLayout->addWidget(makeLabel(QStringLiteral("Checking subscription limits\u2026"), 10.5,
                                         theme().textMuted, pendingPanel));
      pendingLayout->addStretch(1);
      bodyLayout_->addWidget(pendingPanel);
    } else if (!cards.isEmpty()) {
      auto *limitsBlock = new QWidget(body_);
      auto *limitsLayout = new QVBoxLayout(limitsBlock);
      limitsLayout->setContentsMargins(0, 0, 0, 0);
      limitsLayout->setSpacing(8);
      auto *limitsHead = new QHBoxLayout;
      limitsHead->setSpacing(8);
      limitsHead->addWidget(makeLabel(QStringLiteral("Subscription limits"), 11.5,
                                      theme().textSecondary, limitsBlock, QFont::DemiBold));
      limitsHead->addStretch(1);
      if (limitsPending_)
        limitsHead->addWidget(makeLabel(QStringLiteral("Checking more\u2026"), 9,
                                        theme().textMuted, limitsBlock));
      limitsLayout->addLayout(limitsHead);

      auto *cardsRow = new QHBoxLayout;
      cardsRow->setSpacing(10);
      for (const ProviderLimitInfo &info : cards) {
        auto *card = new SurfacePanel(limitsBlock);
        auto *cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(14, 11, 14, 12);
        cardLayout->setSpacing(5);
        auto *cardHead = new QHBoxLayout;
        cardHead->setSpacing(6);
        cardHead->addWidget(makeDot(info.provider, card));
        cardHead->addWidget(makeLabel(info.label, 11, theme().textPrimary, card, QFont::Medium));
        cardHead->addStretch(1);
        const QString badge = info.billing == QStringLiteral("api-key")
            ? QStringLiteral("API key")
            : (!info.plan.isEmpty() ? info.plan : QStringLiteral("Subscription"));
        cardHead->addWidget(makeCapsLabel(badge.toUpper(), 8, theme().textTertiary, card));
        cardLayout->addLayout(cardHead);

        if (!info.note.isEmpty()) {
          auto *noteLabel = makeLabel(info.note, 8.8, theme().textMuted, card);
          noteLabel->setWordWrap(true);
          cardLayout->addWidget(noteLabel);
        }
        if (info.billing == QStringLiteral("api-key")) {
          QString creditsText;
          bool known = false;
          bool partial = false;
          for (const UsageProviderRow &row : data.providers) {
            if (row.kind != info.provider) continue;
            known = row.costKnown;
            partial = row.costUnknown;
            if (known)
              creditsText = QStringLiteral("%1%2 credits \u00b7 %3")
                                .arg(formatCost(row.costUsd),
                                     partial ? QStringLiteral("*") : QString(),
                                     rangeLabelForDays(data.days));
            break;
          }
          if (!known) creditsText = QStringLiteral("Add model pricing in Settings for exact credits");
          auto *creditsLabel = makeLabel(creditsText, 9.5, theme().textSecondary, card);
          creditsLabel->setWordWrap(true);
          cardLayout->addWidget(creditsLabel);
          if (known && partial) {
            auto *partialLabel = makeLabel(
                QStringLiteral("* Add pricing in Settings for unpriced models"), 8.2,
                theme().textMuted, card);
            partialLabel->setWordWrap(true);
            cardLayout->addWidget(partialLabel);
          }
        }
        for (const ProviderLimitWindow &window : info.windows) {
          auto *windowHead = new QHBoxLayout;
          windowHead->setSpacing(6);
          windowHead->addWidget(makeLabel(window.label, 9.2, theme().textSecondary, card));
          windowHead->addStretch(1);
          const double used = qBound(0.0, window.usedPercent, 100.0);
          const QColor tone = window.status == QStringLiteral("rate-limited") || used >= 90
              ? theme().danger
              : (used >= 70 ? theme().warning : theme().success);
          auto *percentLabel = makeLabel(QStringLiteral("%1% used").arg(qRound(used)), 9,
                                         used >= 70 ? tone : theme().textSecondary, card,
                                         QFont::DemiBold);
          windowHead->addWidget(percentLabel);
          cardLayout->addLayout(windowHead);
          auto *bar = new ShareBar(card);
          bar->setFixedHeight(6);
          bar->setSegments({{tone, used}});
          cardLayout->addWidget(bar);
          const QString reset = resetLabel(window.resetAtMs);
          if (!reset.isEmpty()) {
            cardLayout->addWidget(makeLabel(reset, 8.2, theme().textMuted, card));
          }
        }
        cardLayout->addStretch(1);
        card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        cardsRow->addWidget(card, 1);
      }
      limitsLayout->addLayout(cardsRow);
      bodyLayout_->addWidget(limitsBlock);
    }
  }

  // ---- totals
  auto *metricsRow = new QHBoxLayout;
  metricsRow->setSpacing(10);
  const QVector<QPair<QString, QString>> metrics{
      {QStringLiteral("PROCESSED TOKENS"), formatTokens(totals.tokens)},
      {QStringLiteral("CACHED INPUT"), formatTokens(totals.cacheRead)},
      {QStringLiteral("UNCACHED INPUT"), formatTokens(totals.input)},
      {QStringLiteral("OUTPUT"), formatTokens(totals.output)},
      {QStringLiteral("REASONING"), formatTokens(data.totals.reasoning)},
  };
  for (const auto &metric : metrics) {
    auto *card = new SurfacePanel(body_);
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(14, 11, 14, 12);
    cardLayout->setSpacing(3);
    cardLayout->addWidget(makeCapsLabel(metric.first, 8.5, theme().textMuted, card));
    cardLayout->addWidget(makeLabel(metric.second, 15, theme().textPrimary, card, QFont::DemiBold));
    metricsRow->addWidget(card, 1);
  }
  bodyLayout_->addLayout(metricsRow);

  // ---- tokens by type
  if (totals.tokens > 0) {
    auto *typesPanel = new SurfacePanel(body_);
    auto *typesLayout = new QVBoxLayout(typesPanel);
    typesLayout->setContentsMargins(16, 13, 16, 14);
    typesLayout->setSpacing(9);
    auto *typesHead = new QHBoxLayout;
    typesHead->setSpacing(8);
    typesHead->addWidget(makeLabel(QStringLiteral("Tokens by type"), 11.5, theme().textSecondary,
                                   typesPanel, QFont::DemiBold));
    typesHead->addStretch(1);
    typesHead->addWidget(makeLabel(QStringLiteral("%1 total").arg(formatTokens(totals.tokens)), 9.5,
                                   theme().textMuted, typesPanel));
    typesLayout->addLayout(typesHead);

    auto *bar = new ShareBar(typesPanel);
    bar->setFixedHeight(10);
    bar->setSegments({
        {QColor(QStringLiteral("#8d968f")), double(totals.input)},
        {QColor(QStringLiteral("#4d554f")), double(totals.cacheRead)},
        {QColor(QStringLiteral("#c9cfca")), double(totals.cacheWrite)},
        {QColor(QStringLiteral("#4d9c61")), double(totals.output)},
    });
    typesLayout->addWidget(bar);
    auto *legend = new QHBoxLayout;
    legend->setSpacing(18);
    const QVector<QPair<QString, QPair<QColor, qint64>>> keys{
        {QStringLiteral("Input"), {QColor(QStringLiteral("#8d968f")), totals.input}},
        {QStringLiteral("Cache read"), {QColor(QStringLiteral("#4d554f")), totals.cacheRead}},
        {QStringLiteral("Cache write"), {QColor(QStringLiteral("#c9cfca")), totals.cacheWrite}},
        {QStringLiteral("Output"), {QColor(QStringLiteral("#4d9c61")), totals.output}},
    };
    for (const auto &key : keys) {
      auto *cell = new QWidget(typesPanel);
      auto *cellLayout = new QHBoxLayout(cell);
      cellLayout->setContentsMargins(0, 0, 0, 0);
      cellLayout->setSpacing(5);
      auto *dot = new QLabel(QStringLiteral("\u25CF"), cell);
      dot->setFont(uiFont(9));
      QPalette dotPalette;
      dotPalette.setColor(QPalette::WindowText, key.second.first);
      dot->setPalette(dotPalette);
      cellLayout->addWidget(dot);
      cellLayout->addWidget(makeLabel(key.first, 9.5, theme().textMuted, cell));
      cellLayout->addWidget(makeLabel(formatTokens(key.second.second), 9.5, theme().textSecondary, cell,
                                      QFont::DemiBold));
      legend->addWidget(cell);
    }
    legend->addStretch(1);
    typesLayout->addLayout(legend);
    bodyLayout_->addWidget(typesPanel);
  }

  // ---- breakdown
  auto *breakdownPanel = new SurfacePanel(body_);
  auto *breakdownLayout = new QVBoxLayout(breakdownPanel);
  breakdownLayout->setContentsMargins(16, 13, 16, 14);
  breakdownLayout->setSpacing(8);

  auto *breakdownHead = new QHBoxLayout;
  breakdownHead->setSpacing(8);
  breakdownHead->addWidget(makeLabel(QStringLiteral("Breakdown"), 11.5, theme().textSecondary,
                                     breakdownPanel, QFont::DemiBold));
  breakdownHead->addStretch(1);
  breakdownControl_ = new SegmentedControl({QStringLiteral("Model"), hourly ? QStringLiteral("Hour")
                                                                           : QStringLiteral("Day")},
                                           breakdownPanel);
  breakdownControl_->setCurrent(breakdownId_ == QStringLiteral("model") ? 0 : 1);
  breakdownControl_->onChanged = [this](int index) {
    breakdownId_ = index == 0 ? QStringLiteral("model") : QStringLiteral("time");
    rebuild();
  };
  breakdownHead->addWidget(breakdownControl_);
  breakdownLayout->addLayout(breakdownHead);

  auto *table = new QWidget(breakdownPanel);
  auto *tableLayout = new QVBoxLayout(table);
  tableLayout->setContentsMargins(0, 2, 0, 0);
  tableLayout->setSpacing(0);

  auto addTableRow = [&](const QStringList &cells, bool header, const QString &provider) {
    auto *row = new QWidget(table);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, header ? 4 : 7, 0, header ? 6 : 7);
    rowLayout->setSpacing(8);
    auto *rank = makeLabel(cells.value(0), header ? 8.5 : 9.5,
                           header ? theme().textTertiary : theme().textMuted, row);
    if (header) {
      QFont rankFont = rank->font();
      rankFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.6);
      rank->setFont(rankFont);
    }
    rank->setFixedWidth(44);
    rowLayout->addWidget(rank);
    auto *modelCell = new QWidget(row);
    auto *modelLayout = new QHBoxLayout(modelCell);
    modelLayout->setContentsMargins(0, 0, 0, 0);
    modelLayout->setSpacing(6);
    if (!header && !provider.isEmpty()) modelLayout->addWidget(makeDot(provider, modelCell));
    // deepseek-v4.1-flash free models: show the model name under its
    // deepseek-v4.1-flash label instead of the raw upstream id.
    const QString modelText = cells.value(1);
    const QString modelLower = modelText.toLower();
    const bool houseModel = !header && (modelLower.contains(QStringLiteral("muse-ember-1.1"))
                                        || modelLower.contains(QStringLiteral("subq-savant-1.4")));
    const QString shownModel = houseModel
        ? (modelLower.contains(QStringLiteral("muse-ember-1.1"))
               ? QStringLiteral("deepseek-v4.1-flash \u00b7 Muse Ember 1.1")
               : QStringLiteral("deepseek-v4.1-flash \u00b7 SubQ Savant 1.4"))
        : modelText;
    auto *modelLabel = makeLabel(shownModel, header ? 8.5 : 10.5,
                                 header ? theme().textTertiary : theme().textSecondary, modelCell,
                                 header ? QFont::DemiBold : QFont::Normal);
    if (header) {
      QFont headerFont = modelLabel->font();
      headerFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.6);
      modelLabel->setFont(headerFont);
    }
    modelLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    modelLabel->setMinimumWidth(80);
    const QFontMetrics metrics(modelLabel->font());
    modelLabel->setText(metrics.elidedText(shownModel, Qt::ElideMiddle, 320));
    modelLabel->setToolTip(modelText);
    modelLayout->addWidget(modelLabel, 1);
    rowLayout->addWidget(modelCell, 1);
    for (int i = 2; i < cells.size(); ++i) {
      auto *cell = makeLabel(cells[i], header ? 8.5 : 10.5,
                             header ? theme().textTertiary : theme().textSecondary, row,
                             header ? QFont::DemiBold : QFont::Normal);
      if (header) {
        QFont headerFont = cell->font();
        headerFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.6);
        cell->setFont(headerFont);
      }
      cell->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
      cell->setFixedWidth(i == 2 ? 84 : i == 3 ? 64 : 90);
      rowLayout->addWidget(cell);
    }
    tableLayout->addWidget(row);
    if (header) tableLayout->addWidget(new UsageHairline(table));
  };

  addTableRow({QStringLiteral("#"), QStringLiteral("Model"), QStringLiteral("Cost"), QStringLiteral("Share"),
               QStringLiteral("Tokens")}, true, QString());

  auto addEmptyLabel = [&](const QString &text) {
    auto *empty = makeLabel(text, 10, theme().textMuted, table);
    empty->setAlignment(Qt::AlignCenter);
    empty->setContentsMargins(0, 22, 0, 22);
    tableLayout->addWidget(empty);
  };
  auto addPendingRow = [&] {
    if (pendingLabels.isEmpty()) return;
    auto *pendingRow = new QWidget(table);
    auto *pendingLayout = new QHBoxLayout(pendingRow);
    pendingLayout->setContentsMargins(4, 12, 4, 10);
    pendingLayout->setSpacing(8);
    pendingLayout->addWidget(makeLabel(QStringLiteral("Scanning %1\u2026")
                                           .arg(pendingLabels.join(QStringLiteral(", "))),
                                       10, theme().textMuted, pendingRow));
    pendingLayout->addStretch(1);
    tableLayout->addWidget(pendingRow);
  };

  if (breakdownId_ == QStringLiteral("model")) {
    struct ModelRow { QString model; QString provider; qint64 tokens; double cost; bool costKnown; };
    QVector<ModelRow> rows;
    for (const UsageModelRow &row : data.models) {
      if (filterId_ != QStringLiteral("all") && row.provider != filterId_) continue;
      rows.append({row.model, row.provider, row.tokens, row.costUsd, row.costKnown});
    }
    std::sort(rows.begin(), rows.end(), [](const ModelRow &a, const ModelRow &b) { return a.tokens > b.tokens; });
    int index = 1;
    for (const ModelRow &row : rows) {
      const double share = totals.tokens > 0 ? double(row.tokens) / double(totals.tokens) : 0;
      addTableRow({QString::number(index), row.model,
                   row.costKnown ? formatCost(row.cost) : QStringLiteral("\u2014"),
                   formatPercent(share), formatTokens(row.tokens)}, false, row.provider);
      ++index;
    }
    if (rows.isEmpty() && pendingLabels.isEmpty())
      addEmptyLabel(QStringLiteral("No usage recorded in this window yet."));
  } else {
    int rowsAdded = 0;
    for (int i = bucketStart.size() - 1; i >= 0 && rowsAdded < 30; --i) {
      qint64 value = 0;
      double bucketCost = 0;
      if (filterId_ == QStringLiteral("all")) {
        for (const auto &values : seriesValues) value += values.value(i);
        for (const auto &costs : seriesCosts) bucketCost += costs.value(i);
      } else {
        value = seriesValues.value(filterId_).value(i);
        bucketCost = seriesCosts.value(filterId_).value(i);
      }
      if (value == 0 && bucketCost == 0) continue;
      const double share = totals.tokens > 0 ? double(value) / double(totals.tokens) : 0;
      addTableRow({bucketLabels.value(i), hourly ? QStringLiteral("Hour") : QStringLiteral("Day"),
                   formatCost(bucketCost), formatPercent(share), formatTokens(value)}, false,
                  QString());
      ++rowsAdded;
    }
    if (rowsAdded == 0 && pendingLabels.isEmpty())
      addEmptyLabel(QStringLiteral("No usage recorded in this window yet."));
  }
  addPendingRow();
  breakdownLayout->addWidget(table);
  bodyLayout_->addWidget(breakdownPanel);

  bodyLayout_->addStretch(1);
  qreal contentHeight = bodyLayout_->contentsMargins().top() + bodyLayout_->contentsMargins().bottom();
  if (bodyLayout_->count() > 1) contentHeight += bodyLayout_->spacing() * (bodyLayout_->count() - 1);
  for (int i = 0; i < bodyLayout_->count(); ++i) {
    QLayoutItem *item = bodyLayout_->itemAt(i);
    if (!item) continue;
    if (QWidget *widget = item->widget()) contentHeight += widget->sizeHint().height();
    else if (QLayout *layout = item->layout()) contentHeight += layout->sizeHint().height();
    else contentHeight += item->sizeHint().height();
  }
  preferredHeight_ = qBound<qreal>(560, contentHeight + 130, 1400);
  if (card_) card_->setGeometry(cardRect().toRect());
  if (scroll_) scroll_->verticalScrollBar()->setValue(savedScroll);
  update();
}

void UsageOverlay::mousePressEvent(QMouseEvent *event)
{
  if (!cardRect().contains(event->position())) {
    emit closed();
    return;
  }
  QWidget::mousePressEvent(event);
}

void UsageOverlay::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_Escape) {
    emit closed();
    return;
  }
  QWidget::keyPressEvent(event);
}

} // namespace lazycoder

#include "ui/usageoverlay.h"

#include "core/tokens.h"

#include "ui/icons.h"
#include "ui/widgets.h"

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
      {QStringLiteral("lazycoder"), QStringLiteral("LazyCoder"), QColor(QStringLiteral("#4d9c61"))},
      {QStringLiteral("claude"), QStringLiteral("Claude Code"), QColor(QStringLiteral("#d97757"))},
      {QStringLiteral("opencode"), QStringLiteral("OpenCode"), QColor(QStringLiteral("#5b9bbd"))},
      {QStringLiteral("antigravity"), QStringLiteral("Antigravity"), QColor(QStringLiteral("#8c7bd1"))},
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

QLabel *makeDot(const QString &kind, QWidget *parent)
{
  auto *dot = new QLabel(QStringLiteral("\u25CF"), parent);
  dot->setFont(uiFont(9));
  QPalette palette;
  palette.setColor(QPalette::WindowText, providerInfo(kind).color);
  dot->setPalette(palette);
  return dot;
}

QLabel *makeSectionTitle(const QString &text, QWidget *parent)
{
  auto *label = makeLabel(text, 9.5, theme().textTertiary, parent, QFont::DemiBold);
  return label;
}

void clearLayout(QLayout *layout)
{
  while (QLayoutItem *item = layout->takeAt(0)) {
    if (QWidget *widget = item->widget()) widget->deleteLater();
    delete item;
  }
}

} // namespace

// ------------------------------------------------------------ SegmentedControl
SegmentedControl::SegmentedControl(const QStringList &labels, QWidget *parent)
    : QWidget(parent), labels_(labels)
{
  setCursor(Qt::PointingHandCursor);
  setFixedHeight(26);
  setMouseTracking(true);
  repaintOnThemeChange(this);
}

QSize SegmentedControl::sizeHint() const
{
  int width = 6;
  const QFontMetrics metrics(uiFont(10.5));
  for (const QString &label : labels_) width += metrics.horizontalAdvance(label) + 20;
  return QSize(width, 26);
}

void SegmentedControl::setCurrent(int index)
{
  current_ = qBound(0, index, int(labels_.size()) - 1);
  update();
}

QRectF SegmentedControl::itemRect(int index) const
{
  int total = 0;
  QVector<int> widths;
  const QFontMetrics metrics(uiFont(10.5));
  for (const QString &label : labels_) {
    widths.append(metrics.horizontalAdvance(label) + 20);
    total += widths.last();
  }
  const qreal scale = qreal(width() - 8) / qMax(1, total);
  qreal x = 4;
  for (int i = 0; i < index; ++i) x += widths[i] * scale;
  return QRectF(x, 2, widths[index] * scale, height() - 4);
}

void SegmentedControl::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  painter.setPen(QPen(t.borderTertiary, 1));
  painter.setBrush(t.bgSubtle);
  painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
  for (int i = 0; i < labels_.size(); ++i) {
    const QRectF rect = itemRect(i);
    if (i == current_ || i == hover_) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(i == current_ ? t.fillTertiary : t.alpha(t.textMuted, 0.10));
      painter.drawRoundedRect(rect, 5, 5);
    }
    painter.setFont(uiFont(10.5, i == current_ ? QFont::DemiBold : QFont::Normal));
    painter.setPen(i == current_ ? t.textPrimary : t.textTertiary);
    painter.drawText(rect, Qt::AlignCenter, labels_[i]);
  }
}

void SegmentedControl::mousePressEvent(QMouseEvent *event)
{
  for (int i = 0; i < labels_.size(); ++i) {
    if (!itemRect(i).contains(event->position())) continue;
    if (i == current_) return;
    current_ = i;
    update();
    if (onChanged) onChanged(i);
    return;
  }
}

void SegmentedControl::mouseMoveEvent(QMouseEvent *event)
{
  int hover = -1;
  for (int i = 0; i < labels_.size(); ++i) {
    if (itemRect(i).contains(event->position())) { hover = i; break; }
  }
  if (hover != hover_) { hover_ = hover; update(); }
}

void SegmentedControl::leaveEvent(QEvent *event)
{
  QWidget::leaveEvent(event);
  if (hover_ != -1) { hover_ = -1; update(); }
}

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

  painter.setFont(uiFont(8.5));
  for (double fraction : {0.0, 0.5, 1.0}) {
    const double value = max * fraction;
    const qreal y = yAt(value);
    painter.setPen(QPen(t.alpha(t.border, 0.7), 1, Qt::DashLine));
    painter.drawLine(QPointF(left, y), QPointF(width - right, y));
    painter.setPen(t.textMuted);
    painter.drawText(QRectF(0, y - 8, left - 6, 16), Qt::AlignVCenter | Qt::AlignRight,
                     formatTokens(qint64(value)));
  }

  const int step = qMax(1, int(std::ceil(double(count) / 7.0)));
  painter.setPen(t.textMuted);
  for (int i = 0; i < count; ++i) {
    if (i % step != 0 && i != count - 1) continue;
    painter.drawText(QRectF(xAt(i) - 22, height - 15, 44, 13), Qt::AlignCenter, labels_[i]);
  }

  for (const Series &series : series_) {
    if (series.values.isEmpty()) continue;
    QPainterPath line;
    for (int i = 0; i < series.values.size(); ++i) {
      const QPointF point(xAt(i), yAt(series.values[i]));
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
    topColor.setAlphaF(0.28);
    QColor bottomColor = base;
    bottomColor.setAlphaF(0.0);
    gradient.setColorAt(0, topColor);
    gradient.setColorAt(1, bottomColor);
    painter.setPen(Qt::NoPen);
    painter.setBrush(gradient);
    painter.drawPath(area);

    QPen stroke(base, 1.6);
    stroke.setJoinStyle(Qt::RoundJoin);
    stroke.setCapStyle(Qt::RoundCap);
    painter.setPen(stroke);
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(line);
  }

  // Hover guide (T3 UsageProviderChart): vertical line at the snapped
  // bucket plus a dot on each series at that bucket's value.
  if (hoverIndex_ >= 0 && hoverIndex_ < count) {
    const qreal hx = xAt(hoverIndex_);
    painter.setPen(QPen(t.alpha(t.textMuted, 0.6), 1));
    painter.drawLine(QPointF(hx, top), QPointF(hx, top + innerH));
    for (const Series &series : series_) {
      if (hoverIndex_ >= series.values.size()) continue;
      const QPointF point(hx, yAt(series.values[hoverIndex_]));
      painter.setPen(QPen(t.bgElevated, 1.4));
      painter.setBrush(series.color);
      painter.drawEllipse(point, 3.2, 3.2);
    }
  }
}

QString UsageChart::hoverTipText(int index) const
{
  if (index < 0 || index >= labels_.size()) return {};
  const Theme &t = theme();
  QString rows;
  double total = 0;
  for (const Series &series : series_) {
    const double value = index < series.values.size() ? series.values[index] : 0;
    total += value;
    rows += QStringLiteral("<tr><td><span style=\"color:%1\">&#9679;</span></td>"
                           "<td style=\"color:%2\">%3</td>"
                           "<td align=\"right\" style=\"color:%4\">%5</td></tr>")
                .arg(series.color.name(), t.textMuted.name(),
                     series.name.toHtmlEscaped(), t.textPrimary.name(),
                     formatTokens(qint64(value)));
  }
  return QStringLiteral(
             "<div style=\"color:%1\">%2</div>"
             "<table cellspacing=\"3\" cellpadding=\"0\">%3"
             "<tr><td></td><td style=\"color:%1\">Total</td>"
             "<td align=\"right\"><b>%4</b></td></tr></table>")
      .arg(t.textMuted.name(), labels_.at(index).toHtmlEscaped(), rows,
           formatTokens(qint64(total)));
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
  double total = 0;
  for (const auto &segment : segments_) total += segment.second;
  if (total <= 0) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.fillTertiary);
    painter.drawRoundedRect(QRectF(rect()), 4, 4);
    return;
  }
  painter.setPen(Qt::NoPen);
  painter.setBrush(t.fillTertiary);
  painter.drawRoundedRect(QRectF(rect()), 4, 4);

  QPainterPath clip;
  clip.addRoundedRect(QRectF(rect()), 4, 4);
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
  painter.setPen(QPen(theme().borderTertiary, 1));
  painter.setBrush(theme().bgSubtle);
  painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
}

// --------------------------------------------------------------- UsageOverlay
UsageOverlay::UsageOverlay(QWidget *parent) : QWidget(parent)
{
  setFocusPolicy(Qt::StrongFocus);
  repaintOnThemeChange(this);

  card_ = new QWidget(this);
  auto *outer = new QVBoxLayout(card_);
  outer->setContentsMargins(24, 20, 24, 14);
  outer->setSpacing(11);

  auto *header = new QHBoxLayout;
  header->setSpacing(10);
  auto *titles = new QVBoxLayout;
  titles->setSpacing(2);
  titles->addWidget(makeLabel(QStringLiteral("Usage"), 16, theme().textPrimary, card_, QFont::DemiBold));
  titles->addWidget(makeLabel(QStringLiteral("Tokens and estimated API cost across your sessions"),
                              10, theme().textTertiary, card_));
  header->addLayout(titles);
  header->addStretch(1);
  auto *close = new IconButton(QStringLiteral("close"), 14, card_);
  close->setFixedSize(26, 26);
  close->setRadius(8);
  connect(close, &QAbstractButton::clicked, this, &UsageOverlay::closed);
  header->addWidget(close, 0, Qt::AlignTop);
  outer->addLayout(header);

  auto *controls = new QHBoxLayout;
  controls->setSpacing(8);
  range_ = new SegmentedControl({QStringLiteral("Past 24h"), QStringLiteral("7 days"),
                                 QStringLiteral("30 days"), QStringLiteral("90 days")}, card_);
  range_->onChanged = [this](int index) {
    days_ = index == 0 ? 1 : index == 1 ? 7 : index == 2 ? 30 : 90;
    emit rangeChanged(days_);
    rebuild();
  };
  controls->addWidget(range_);
  metricControl_ = new SegmentedControl({QStringLiteral("Tokens"), QStringLiteral("Cost")}, card_);
  metricControl_->onChanged = [this](int index) {
    metricId_ = index == 0 ? QStringLiteral("tokens") : QStringLiteral("cost");
    rebuild();
  };
  controls->addWidget(metricControl_);
  controls->addStretch(1);
  filterButton_ = new PillButton(QStringLiteral("All providers"), QStringLiteral("chevron-down"), card_);
  connect(filterButton_, &QAbstractButton::clicked, this, &UsageOverlay::openFilterMenu);
  controls->addWidget(filterButton_);
  outer->addLayout(controls);

  scroll_ = new ScrollArea(card_);
  scroll_->setBackgroundRole(false);
  scroll_->setWidgetResizable(true);
  scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  body_ = new QWidget;
  bodyLayout_ = new QVBoxLayout(body_);
  bodyLayout_->setContentsMargins(0, 0, 0, 0);
  bodyLayout_->setSpacing(16);
  bodyLayout_->addStretch(1);
  scroll_->setWidget(body_);
  outer->addWidget(scroll_, 1);

  loadingLabel_ = makeLabel(QStringLiteral("Loading usage…"), 13, theme().textSecondary, this);
  loadingLabel_->setAlignment(Qt::AlignCenter);
  loadingLabel_->hide();

  rebuild();
}

void UsageOverlay::setLoading(bool loading)
{
  if (loadingLabel_) {
    loadingLabel_->setGeometry(cardRect().toRect());
    loadingLabel_->setVisible(loading);
    if (loading) loadingLabel_->raise();
  }
  if (range_) range_->setEnabled(true); // generation-guarded upstream; staying responsive matters more
}

void UsageOverlay::setSummary(const UsageSummary &summary)
{
  summary_ = summary;
  rebuild();
}

QRectF UsageOverlay::cardRect() const
{
  const qreal width = qMin<qreal>(880, this->width() - 72);
  const qreal height = this->height() - 56;
  return QRectF((this->width() - width) / 2.0, 28, width, height);
}

void UsageOverlay::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  card_->setGeometry(cardRect().toRect());
  if (loadingLabel_) loadingLabel_->setGeometry(cardRect().toRect());
  update();
}

void UsageOverlay::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  painter.fillRect(rect(), QColor(0, 0, 0, t.dark ? 150 : 70));
  painter.setPen(QPen(t.border, 1));
  painter.setBrush(t.bgLayout);
  painter.drawRoundedRect(cardRect(), 12, 12);
}

void UsageOverlay::openFilterMenu()
{
  QMenu menu(this);
  QAction *all = menu.addAction(QStringLiteral("All providers"));
  all->setCheckable(true);
  all->setChecked(filterId_ == QStringLiteral("all"));
  menu.addSeparator();
  QVector<QAction *> actions;
  for (const ProviderInfo &info : providers()) {
    QAction *action = menu.addAction(info.label);
    action->setCheckable(true);
    action->setChecked(filterId_ == info.kind);
    actions.append(action);
  }
  QAction *chosen = menu.exec(filterButton_->mapToGlobal(QPoint(0, filterButton_->height() + 4)));
  if (!chosen) return;
  if (chosen == all) filterId_ = QStringLiteral("all");
  for (int i = 0; i < actions.size(); ++i) {
    if (chosen == actions[i]) filterId_ = providers()[i].kind;
  }
  filterButton_->setText(filterId_ == QStringLiteral("all") ? QStringLiteral("All providers")
                                                    : providerInfo(filterId_).label);
  rebuild();
}

void UsageOverlay::rebuild()
{
  clearLayout(bodyLayout_);

  // Data comes from UsageService (real per-message usage + local tools);
  // nothing is estimated here any more.
  const UsageSummary &data = summary_;
  const bool hourly = data.resolution == QStringLiteral("hour");

  struct Split {
    qint64 input = 0, cacheRead = 0, cacheWrite = 0, output = 0, tokens = 0;
    int sessions = 0;
    double cost = 0;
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
    byProvider.insert(row.kind, split);
  }
  const auto sourceNote = [&data](const QString &kind) {
    for (const UsageSource &source : data.sources) {
      if (source.kind == kind) return source.note;
    }
    return QString();
  };

  QVector<qint64> bucketStart;
  QHash<QString, QVector<qint64>> seriesValues;
  for (const UsageSeriesBucket &bucket : data.series) {
    bucketStart.append(bucket.start);
    for (auto it = bucket.values.constBegin(); it != bucket.values.constEnd(); ++it) {
      QVector<qint64> &values = seriesValues[it.key()];
      if (values.size() < bucketStart.size()) values.resize(bucketStart.size());
      values[bucketStart.size() - 1] = it.value();
    }
  }
  for (auto it = seriesValues.begin(); it != seriesValues.end(); ++it) {
    it->resize(bucketStart.size());
  }

  const bool showCost = metricId_ == QStringLiteral("cost");
  const QString metricLabel = showCost ? QStringLiteral("cost") : QStringLiteral("tokens");

  QStringList bucketLabels;
  for (qint64 start : bucketStart) bucketLabels << (hourly ? hourLabel(start) : dayLabel(start));

  // ---- summary + chart
  auto *grid = new QHBoxLayout;
  grid->setSpacing(16);

  auto *summary = new SurfacePanel(body_);
  auto *summaryLayout = new QVBoxLayout(summary);
  summaryLayout->setContentsMargins(16, 14, 16, 14);
  summaryLayout->setSpacing(8);
  const QString figure = showCost ? formatCost(totals.cost) : formatTokens(totals.tokens);
  summaryLayout->addWidget(makeLabel(figure, 26, theme().textPrimary, summary, QFont::DemiBold));
  summaryLayout->addWidget(makeLabel(QStringLiteral("%1 %2%3").arg(totals.sessions)
                                         .arg(totals.sessions == 1 ? QStringLiteral("session") : QStringLiteral("sessions"))
                                         .arg(showCost ? QStringLiteral(" \u00b7 API estimate") : QString()),
                                     9.5, theme().textMuted, summary));

  QVector<ProviderInfo> shown;
  if (filterId_ == QStringLiteral("all")) shown = providers();
  else shown.append(providerInfo(filterId_));

  int shownRows = 0;
  for (const ProviderInfo &info : shown) {
    const Split split = byProvider.value(info.kind);
    auto *row = new QWidget(summary);
    auto *rowLayout = new QVBoxLayout(row);
    rowLayout->setContentsMargins(0, 6, 0, 0);
    rowLayout->setSpacing(1);

    auto *top = new QHBoxLayout;
    top->setSpacing(6);
    top->addWidget(makeDot(info.kind, row));
    top->addWidget(makeLabel(info.label, 11.5, theme().textPrimary, row, QFont::Medium));
    top->addWidget(makeLabel(QStringLiteral("%1 %2").arg(split.sessions)
                                 .arg(split.sessions == 1 ? QStringLiteral("session") : QStringLiteral("sessions")),
                             9, theme().textMuted, row));
    top->addStretch(1);
    top->addWidget(makeLabel(showCost ? formatCost(split.cost) : formatTokens(split.tokens),
                             11.5, theme().textPrimary, row, QFont::DemiBold));
    rowLayout->addLayout(top);

    QString sub;
    if (split.sessions == 0 && split.tokens == 0) {
      const QString note = sourceNote(info.kind);
      sub = note.isEmpty() ? QStringLiteral("No usage recorded") : note;
    } else {
      const double share = showCost ? (totals.cost > 0 ? split.cost / totals.cost : 0)
                                    : (totals.tokens > 0 ? double(split.tokens) / double(totals.tokens) : 0);
      sub = QStringLiteral("%1 of %2 \u00b7 %3").arg(formatPercent(share), metricLabel)
                .arg(showCost ? formatTokens(split.tokens) + QStringLiteral(" tokens") : formatCost(split.cost));
    }
    auto *subLabel = makeLabel(sub, 9, theme().textMuted, row);
    subLabel->setContentsMargins(14, 0, 0, 0);
    rowLayout->addWidget(subLabel);
    summaryLayout->addWidget(row);
    ++shownRows;
  }
  if (shownRows == 0) {
    summaryLayout->addWidget(makeLabel(QStringLiteral("No usage recorded in this window yet."),
                                       10, theme().textMuted, summary));
  }
  summaryLayout->addStretch(1);
  summary->setFixedWidth(300);
  grid->addWidget(summary, 0, Qt::AlignTop);

  auto *chartCol = new QWidget(body_);
  auto *chartLayout = new QVBoxLayout(chartCol);
  chartLayout->setContentsMargins(0, 0, 0, 0);
  chartLayout->setSpacing(6);
  const QString chartTitle = QStringLiteral("%1 %2").arg(hourly ? QStringLiteral("Hourly") : QStringLiteral("Daily"),
                                                         showCost ? QStringLiteral("cost") : QStringLiteral("processed tokens"));
  chartLayout->addWidget(makeSectionTitle(chartTitle, chartCol));

  QVector<UsageChart::Series> series;
  for (const ProviderInfo &info : shown) {
    UsageChart::Series entry;
    entry.name = info.label;
    entry.color = info.color;
    const QVector<qint64> values = seriesValues.value(info.kind);
    for (qint64 value : values) entry.values.append(double(value));
    if (std::any_of(entry.values.begin(), entry.values.end(), [](double v) { return v > 0; })) {
      series.append(entry);
    }
  }
  auto *chart = new UsageChart(chartCol);
  chart->setData(bucketLabels, series);
  chartLayout->addWidget(chart);
  grid->addWidget(chartCol, 1);

  auto *gridHost = new QWidget(body_);
  gridHost->setLayout(grid);
  grid->setContentsMargins(0, 0, 0, 0);
  bodyLayout_->addWidget(gridHost);

  // ---- totals
  auto *totalsBlock = new QWidget(body_);
  auto *totalsLayout = new QVBoxLayout(totalsBlock);
  totalsLayout->setContentsMargins(0, 0, 0, 0);
  totalsLayout->setSpacing(6);
  totalsLayout->addWidget(makeSectionTitle(QStringLiteral("Totals"), totalsBlock));
  auto *metricsRow = new QHBoxLayout;
  metricsRow->setSpacing(10);
  const QVector<QPair<QString, QString>> metrics{
      {QStringLiteral("Processed tokens"), formatTokens(totals.tokens)},
      {QStringLiteral("Cached input"), formatTokens(totals.cacheRead)},
      {QStringLiteral("Uncached input"), formatTokens(totals.input)},
      {QStringLiteral("Output"), formatTokens(totals.output)},
      {QStringLiteral("Cache savings"), formatCost(0)},
  };
  for (const auto &metric : metrics) {
    auto *cell = new QWidget(totalsBlock);
    auto *cellLayout = new QVBoxLayout(cell);
    cellLayout->setContentsMargins(0, 0, 0, 0);
    cellLayout->setSpacing(2);
    cellLayout->addWidget(makeLabel(metric.first, 9.5, theme().textMuted, cell));
    cellLayout->addWidget(makeLabel(metric.second, 13, theme().textPrimary, cell, QFont::DemiBold));
    metricsRow->addWidget(cell, 1);
  }
  totalsLayout->addLayout(metricsRow);
  bodyLayout_->addWidget(totalsBlock);

  // ---- tokens by type
  if (totals.tokens > 0) {
    auto *typesBlock = new QWidget(body_);
    auto *typesLayout = new QVBoxLayout(typesBlock);
    typesLayout->setContentsMargins(0, 0, 0, 0);
    typesLayout->setSpacing(6);
    typesLayout->addWidget(makeSectionTitle(QStringLiteral("Tokens by type"), typesBlock));
    auto *bar = new ShareBar(typesBlock);
    bar->setSegments({
        {QColor(QStringLiteral("#8d968f")), double(totals.input)},
        {QColor(QStringLiteral("#4d554f")), double(totals.cacheRead)},
        {QColor(QStringLiteral("#c9cfca")), double(totals.cacheWrite)},
        {QColor(QStringLiteral("#4d9c61")), double(totals.output)},
    });
    typesLayout->addWidget(bar);
    auto *legend = new QHBoxLayout;
    legend->setSpacing(14);
    const QVector<QPair<QString, QPair<QColor, qint64>>> keys{
        {QStringLiteral("Input"), {QColor(QStringLiteral("#8d968f")), totals.input}},
        {QStringLiteral("Cache read"), {QColor(QStringLiteral("#4d554f")), totals.cacheRead}},
        {QStringLiteral("Cache write"), {QColor(QStringLiteral("#c9cfca")), totals.cacheWrite}},
        {QStringLiteral("Output"), {QColor(QStringLiteral("#4d9c61")), totals.output}},
    };
    for (const auto &key : keys) {
      auto *cell = new QWidget(typesBlock);
      auto *cellLayout = new QHBoxLayout(cell);
      cellLayout->setContentsMargins(0, 0, 0, 0);
      cellLayout->setSpacing(5);
      auto *dot = new QLabel(QStringLiteral("\u25CF"), cell);
      dot->setFont(uiFont(8));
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
    bodyLayout_->addWidget(typesBlock);
  }

  // ---- breakdown
  auto *breakdownBlock = new QWidget(body_);
  auto *breakdownLayout = new QVBoxLayout(breakdownBlock);
  breakdownLayout->setContentsMargins(0, 0, 0, 0);
  breakdownLayout->setSpacing(6);

  auto *breakdownHead = new QHBoxLayout;
  breakdownHead->setSpacing(8);
  breakdownHead->addWidget(makeSectionTitle(QStringLiteral("Breakdown"), breakdownBlock));
  breakdownHead->addStretch(1);
  breakdownControl_ = new SegmentedControl({QStringLiteral("Model"), hourly ? QStringLiteral("Hour") : QStringLiteral("Day")},
                                    breakdownBlock);
  breakdownControl_->setCurrent(breakdownId_ == QStringLiteral("model") ? 0 : 1);
  breakdownControl_->onChanged = [this](int index) {
    breakdownId_ = index == 0 ? QStringLiteral("model") : QStringLiteral("time");
  };
  breakdownHead->addWidget(breakdownControl_);
  breakdownLayout->addLayout(breakdownHead);

  auto *table = new QWidget(breakdownBlock);
  auto *tableLayout = new QVBoxLayout(table);
  tableLayout->setContentsMargins(0, 4, 0, 0);
  tableLayout->setSpacing(0);

  auto addTableRow = [&](const QStringList &cells, bool header, const QString &provider) {
    auto *row = new QWidget(table);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, header ? 4 : 6, 0, header ? 6 : 6);
    rowLayout->setSpacing(8);
    auto *rank = makeLabel(cells.value(0), header ? 9 : 9.5,
                           header ? theme().textTertiary : theme().textMuted, row);
    rank->setFixedWidth(44);
    rowLayout->addWidget(rank);
    auto *modelCell = new QWidget(row);
    auto *modelLayout = new QHBoxLayout(modelCell);
    modelLayout->setContentsMargins(0, 0, 0, 0);
    modelLayout->setSpacing(6);
    if (!header && !provider.isEmpty()) modelLayout->addWidget(makeDot(provider, modelCell));
    auto *modelLabel = makeLabel(cells.value(1), header ? 9 : 10,
                                 header ? theme().textTertiary : theme().textSecondary, modelCell);
    modelLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    modelLabel->setMinimumWidth(80);
    const QFontMetrics metrics(modelLabel->font());
    modelLabel->setText(metrics.elidedText(cells.value(1), Qt::ElideMiddle, 260));
    modelLabel->setToolTip(cells.value(1));
    modelLayout->addWidget(modelLabel, 1);
    rowLayout->addWidget(modelCell, 1);
    for (int i = 2; i < cells.size(); ++i) {
      auto *cell = makeLabel(cells[i], header ? 9 : 10,
                             header ? theme().textTertiary : theme().textSecondary, row);
      cell->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
      cell->setFixedWidth(i == 2 ? 84 : i == 3 ? 64 : 90);
      rowLayout->addWidget(cell);
    }
    tableLayout->addWidget(row);
    if (header) {
      auto *line = new QWidget(table);
      line->setFixedHeight(1);
      QPalette palette = line->palette();
      palette.setColor(QPalette::Window, theme().borderTertiary);
      line->setAutoFillBackground(true);
      line->setPalette(palette);
      tableLayout->addWidget(line);
    }
  };

  addTableRow({QStringLiteral("#"), QStringLiteral("Model"), QStringLiteral("Cost"), QStringLiteral("Share"),
               QStringLiteral("Tokens")}, true, QString());

  if (breakdownId_ == QStringLiteral("model")) {
    struct ModelRow { QString model; QString provider; qint64 tokens; double cost; };
    QVector<ModelRow> rows;
    for (const UsageModelRow &row : data.models) {
      if (filterId_ != QStringLiteral("all") && row.provider != filterId_) continue;
      rows.append({row.model, row.provider, row.tokens, row.costUsd});
    }
    std::sort(rows.begin(), rows.end(), [](const ModelRow &a, const ModelRow &b) { return a.tokens > b.tokens; });
    int index = 1;
    for (const ModelRow &row : rows) {
      const double share = totals.tokens > 0 ? double(row.tokens) / double(totals.tokens) : 0;
      addTableRow({QString::number(index), row.model, formatCost(row.cost), formatPercent(share),
                   formatTokens(row.tokens)}, false, row.provider);
      ++index;
    }
    if (rows.isEmpty()) addTableRow({QString(), QStringLiteral("No usage in this window.")}, false, QString());
  } else {
    int rowsAdded = 0;
    for (int i = bucketStart.size() - 1; i >= 0 && rowsAdded < 30; --i) {
      qint64 value = 0;
      if (filterId_ == QStringLiteral("all")) {
        for (const auto &values : seriesValues) value += values.value(i);
      } else {
        value = seriesValues.value(filterId_).value(i);
      }
      if (value == 0) continue;
      const double share = totals.tokens > 0 ? double(value) / double(totals.tokens) : 0;
      addTableRow({bucketLabels.value(i), hourly ? QStringLiteral("Hour") : QStringLiteral("Day"),
                   formatCost(0), formatPercent(share), formatTokens(value)}, false, QString());
      ++rowsAdded;
    }
    if (rowsAdded == 0) addTableRow({QString(), QStringLiteral("No usage in this window.")}, false, QString());
  }
  breakdownLayout->addWidget(table);
  bodyLayout_->addWidget(breakdownBlock);

  bodyLayout_->addStretch(1);
  bodyLayout_->invalidate();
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

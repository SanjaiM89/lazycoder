// Usage dashboard (renderer/usage.js): provider rows, an area chart over the
// selected range, totals by token type, a share bar and a breakdown table.
// Aggregated from the stored sessions and their models.
#pragma once

#include "platform/providerlimits.h"
#include "platform/usageservice.h"
#include "ui/widgets.h"

#include <QLabel>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <functional>

class QVBoxLayout;

namespace lazycoder {

// Usage-dashboard segmented control: the shared glass segmented widget
// (spring thumb that lifts on press) with the legacy callback API.
class SegmentedControl : public GlassSegmentedControl {
public:
  explicit SegmentedControl(const QStringList &labels, QWidget *parent = nullptr)
      : GlassSegmentedControl(labels, 26, parent)
  {
    connect(this, &GlassSegmentedControl::currentIndexChanged, this,
            [this](int index) {
              if (onChanged)
                onChanged(index);
            });
  }
  void setCurrent(int index) { setCurrentIndex(index, false); }
  int current() const { return currentIndex(); }
  std::function<void(int)> onChanged;
};

// Area chart of processed tokens per bucket, one line and gradient per provider.
// Hover snaps to the nearest bucket (T3 UsageProviderChart): a vertical
// guide line, a dot on each series, and a tooltip with that bucket's
// per-provider tokens and total.
class UsageChart : public QWidget {
public:
  struct Series {
    QString name;
    QColor color;
    QVector<double> values;
  };

  explicit UsageChart(QWidget *parent = nullptr);
  void setData(const QStringList &labels, const QVector<Series> &series);
  void setCostMode(bool cost) { costMode_ = cost; update(); }
  QSize sizeHint() const override { return QSize(760, 220); }
  int hoveredIndex() const { return hoverIndex_; }

protected:
  void paintEvent(QPaintEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void leaveEvent(QEvent *event) override;

private:
  QString hoverTipText(int index) const;

  QStringList labels_;
  QVector<Series> series_;
  int hoverIndex_ = -1;
  bool costMode_ = false;
};

// Horizontal stacked share bar (tokens by type).
class ShareBar : public QWidget {
public:
  explicit ShareBar(QWidget *parent = nullptr);
  void setSegments(const QVector<QPair<QColor, double>> &segments);
  QSize sizeHint() const override { return QSize(200, 8); }

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  QVector<QPair<QColor, double>> segments_;
};

// Rounded panel with a border, used for the summary block.
class SurfacePanel : public QWidget {
  Q_OBJECT
public:
  explicit SurfacePanel(QWidget *parent = nullptr);

protected:
  void paintEvent(QPaintEvent *event) override;
};

class UsageOverlay : public QWidget {
  Q_OBJECT
public:
  explicit UsageOverlay(QWidget *parent = nullptr);
  void setSummary(const UsageSummary &summary);
  // Background provider scans in flight: drives the header status/spinner
  // while partial summaries stream into the dashboard.
  void setLoading(bool loading);
  void setLimitInfo(const ProviderLimitInfo &info);
  void setLimitsPending(bool pending);
  int days() const { return days_; }

signals:
  void closed();
  void rangeChanged(int days);
  void refreshRequested(int days);

protected:
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  void rebuild();
  void updateStatus();
  void openFilterMenu();
  QRectF cardRect() const;

  UsageSummary summary_;
  QWidget *card_ = nullptr;
  QWidget *body_ = nullptr;
  QVBoxLayout *bodyLayout_ = nullptr;
  class ScrollArea *scroll_ = nullptr;
  QLabel *statusLabel_ = nullptr;
  Spinner *spinner_ = nullptr;
  bool loading_ = false;
  bool limitsPending_ = false;
  QHash<QString, ProviderLimitInfo> limits_;
  qreal preferredHeight_ = 840;
  SegmentedControl *range_ = nullptr;
  SegmentedControl *metricControl_ = nullptr;
  SegmentedControl *breakdownControl_ = nullptr;
  class PillButton *filterButton_ = nullptr;
  int days_ = 1;
  QString metricId_ = QStringLiteral("tokens");
  QString breakdownId_ = QStringLiteral("model");
  QString filterId_ = QStringLiteral("all");
};

} // namespace lazycoder

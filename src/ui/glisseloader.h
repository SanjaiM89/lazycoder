// Apple-style frosted glass loader ported from glisse-liquid-glass
// (https://codeberg.org/sanjaim89/glisse-liquid-glass): 8-spoke spinning
// indicator inside a circular orb, rounded frosted card, label, optional detail
// and indeterminate sliding pill bar.
#pragma once

#include <QString>
#include <QWidget>

class QGraphicsOpacityEffect;
class QTimer;

namespace lazycoder {

class GlisseLoaderOverlay : public QWidget {
  Q_OBJECT
public:
  explicit GlisseLoaderOverlay(QWidget *parent = nullptr);

  void showMessage(const QString &label, const QString &detail = QString());
  void fadeOut(int durationMs = 180);

protected:
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  void syncTimers();

  QString label_ = QStringLiteral("Loading");
  QString detail_;
  qreal spinPhase_ = 0.0; // 0..1 over 800ms
  qreal barPhase_ = 0.0;  // 0..1 over 1150ms
  QTimer *timer_ = nullptr;
  QGraphicsOpacityEffect *opacity_ = nullptr;
  qint64 startMs_ = 0;
  bool fading_ = false;
};

} // namespace lazycoder

// Voice-input UI shared by every Composer: mic button, waveform, download bar
// and the first-use TinyASR setup dialog.
#pragma once

#include "audio/audiohardware.h"
#include "audio/audiomodels.h"

#include <QAbstractButton>
#include <QTimer>
#include <QVector>
#include <QWidget>

class QLabel;

namespace lazycoder {

class IconButton;

namespace audio {

class MicButton : public QAbstractButton {
  Q_OBJECT
public:
  explicit MicButton(QWidget *parent = nullptr);

  void setActive(bool active);
  void setBusy(bool busy);
  bool isActive() const { return active_; }
  bool isBusy() const { return busy_; }

signals:
  void settingsRequested();

protected:
  void paintEvent(QPaintEvent *event) override;
  void enterEvent(QEnterEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void focusInEvent(QFocusEvent *event) override;
  void focusOutEvent(QFocusEvent *event) override;

private:
  bool active_ = false;
  bool busy_ = false;
  bool hovered_ = false;
  bool keyboardFocus_ = false;
};

class AudioWaveWidget : public QWidget {
  Q_OBJECT
public:
  explicit AudioWaveWidget(QWidget *parent = nullptr);

  void setActive(bool active);
  bool isActive() const { return active_; }
  void setLevel(qreal level);
  QSize sizeHint() const override;

protected:
  void paintEvent(QPaintEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;

private:
  void tick();
  void updateTimer();

  QTimer timer_;
  QVector<qreal> history_;
  qreal level_ = 0.0;
  int phase_ = 0;
  bool active_ = false;
};

class AudioDownloadBar : public QWidget {
  Q_OBJECT
public:
  explicit AudioDownloadBar(QWidget *parent = nullptr);

  void showProgress(qint64 received, qint64 total, const QString &fileName);
  void showMessage(const QString &text, bool error = false, bool complete = false);
  qreal progress() const { return progress_; }

signals:
  void closeRequested();

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  void setTextAndState(const QString &text, bool error, bool complete);

  QLabel *label_ = nullptr;
  IconButton *close_ = nullptr;
  qreal progress_ = 0.0;
  bool error_ = false;
  bool complete_ = false;
  bool showProgressTrack_ = false;
};

struct AudioSetupResult {
  bool accepted = false;
  AudioPreferences preferences;
};

bool showAudioSetupDialog(QWidget *parent, const HardwareInfo &hardware,
                          const AudioPreferences &preferences, bool installed,
                          bool downloading, qreal downloadProgress,
                          AudioSetupResult *result);

} // namespace audio
} // namespace lazycoder

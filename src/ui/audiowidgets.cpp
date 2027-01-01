#include "ui/audiowidgets.h"

#include "core/theme.h"
#include "ui/glass_surfaces.h"
#include "ui/glass_prompts.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QComboBox>
#include <QDir>
#include <QEventLoop>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

namespace lazycoder::audio {

namespace {

QColor mixColor(const QColor &from, const QColor &to, qreal t)
{
  const qreal k = qBound<qreal>(0.0, t, 1.0);
  return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * k,
                          from.greenF() + (to.greenF() - from.greenF()) * k,
                          from.blueF() + (to.blueF() - from.blueF()) * k,
                          from.alphaF() + (to.alphaF() - from.alphaF()) * k);
}

QString comboStyle()
{
  const Theme &t = theme();
  return QStringLiteral(
      "QComboBox{background:%1;color:%2;border:1px solid %3;border-radius:7px;"
      "padding:6px 9px;font-size:12px;}"
      "QComboBox::drop-down{border:0;width:22px;}"
      "QComboBox QAbstractItemView{background:%1;color:%2;border:1px solid %3;"
      "selection-background-color:%4;selection-color:%5;outline:0;}")
      .arg(t.bgElevated.name(), t.textPrimary.name(), t.borderStrong.name(),
           t.violet.name(), t.selectionFg.name());
}

QLabel *mutedText(const QString &text, QWidget *parent, int size = 12)
{
  auto *label = new QLabel(text, parent);
  label->setFont(uiFont(size));
  label->setWordWrap(true);
  QPalette palette = label->palette();
  palette.setColor(QPalette::WindowText, theme().textSecondary);
  label->setPalette(palette);
  return label;
}

class ComputeOptionRow : public QAbstractButton {
public:
  ComputeOptionRow(ComputeMode mode, const QString &title, const QString &description,
                   QWidget *parent = nullptr)
      : QAbstractButton(parent), title_(title), description_(description)
  {
    setObjectName(QStringLiteral("audioCompute_") + computeModeKey(mode));
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setFixedHeight(46);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName(title);
    setToolTip(description);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const bool checked = isChecked();
    const bool hot = underMouse() || hasFocus();
    painter.setPen(QPen(checked ? t.violet : (hot ? t.violetFocus : t.borderTertiary), 1));
    painter.setBrush(checked ? t.alpha(t.violet, 0.14) : (hot ? t.bgHover : t.bgElevated));
    painter.drawRoundedRect(r, 8, 8);

    const QRectF radio(12, (height() - 14) / 2.0, 14, 14);
    painter.setPen(QPen(checked ? t.violet : t.textMuted, 1.4));
    painter.setBrush(checked ? t.violet : Qt::NoBrush);
    painter.drawEllipse(radio);
    if (checked) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.violetFg);
      painter.drawEllipse(radio.center(), 3, 3);
    }

    const qreal textX = 36;
    const qreal textW = width() - textX - 12;
    painter.setFont(uiFont(12, QFont::DemiBold));
    painter.setPen(checked ? t.textPrimary : t.textSecondary);
    painter.drawText(QRectF(textX, 6, textW, 16), Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(uiFont(12, QFont::DemiBold)).elidedText(title_, Qt::ElideRight, int(textW)));
    painter.setFont(uiFont(10.5));
    painter.setPen(checked ? t.textSecondary : t.textMuted);
    painter.drawText(QRectF(textX, 22, textW, 17), Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(uiFont(10.5)).elidedText(description_, Qt::ElideRight, int(textW)));
    if (hasFocus()) {
      painter.setPen(QPen(t.violetFocus, 1.25));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(r.adjusted(1.5, 1.5, -1.5, -1.5), 7, 7);
    }
  }

private:
  QString title_;
  QString description_;
};

} // namespace

MicButton::MicButton(QWidget *parent) : QAbstractButton(parent)
{
  setObjectName(QStringLiteral("audioMicButton"));
  setFixedSize(28, 28);
  setCursor(Qt::PointingHandCursor);
  setAttribute(Qt::WA_Hover);
  setFocusPolicy(Qt::StrongFocus);
  setAccessibleName(QStringLiteral("Voice input"));
  setToolTip(QStringLiteral("Voice input (TinyASR)"));
  repaintOnThemeChange(this);
}

void MicButton::setActive(bool active)
{
  if (active_ == active) return;
  active_ = active;
  setAccessibleDescription(active ? QStringLiteral("Listening — click to stop") : QString());
  update();
}

void MicButton::setBusy(bool busy)
{
  if (busy_ == busy) return;
  busy_ = busy;
  update();
}

void MicButton::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  if (isDown()) {
    painter.translate(r.center());
    painter.scale(0.94, 0.94);
    painter.translate(-r.center());
  }
  if (active_) {
    QLinearGradient gradient(r.topLeft(), r.topRight());
    gradient.setColorAt(0, t.violetGradientStart);
    gradient.setColorAt(1, t.violet);
    painter.setPen(QPen(t.violetFocus, 1.2));
    painter.setBrush(gradient);
    painter.drawEllipse(r);
    painter.setPen(QPen(t.alpha(t.violet, 0.35), 1.4));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(r.adjusted(-1.5, -1.5, 1.5, 1.5));
  } else {
    if (!backdrop::surface(this, painter, r, r.width() / 2, backdrop::Level::Control)) {
      painter.setPen(QPen(mixColor(t.borderStrong, t.violetFocus, hovered_ ? 0.5 : 0.0), 1));
      painter.setBrush(mixColor(t.bgElevated, t.bgHover, hovered_ ? 1.0 : 0.0));
      painter.drawEllipse(r);
    }
  }
  const QColor ink = active_ ? t.violetFg : (hovered_ ? t.textPrimary : t.textSecondary);
  if (busy_ && !active_) painter.setOpacity(0.55);
  paintIcon(painter, QStringLiteral("microphone"), QRectF(6, 6, 16, 16), ink, 1.7);
  painter.setOpacity(1.0);
  if (busy_ && !active_) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.violet);
    painter.drawEllipse(QPointF(width() - 6.5, 6.5), 2.2, 2.2);
  }
  if (keyboardFocus_) {
    painter.setPen(QPen(t.violetFocus, 1.4));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75));
  }
}

void MicButton::enterEvent(QEnterEvent *event)
{
  hovered_ = true;
  update();
  QAbstractButton::enterEvent(event);
}

void MicButton::leaveEvent(QEvent *event)
{
  hovered_ = false;
  update();
  QAbstractButton::leaveEvent(event);
}

void MicButton::mousePressEvent(QMouseEvent *event)
{
  if (event->button() == Qt::RightButton) {
    emit settingsRequested();
    event->accept();
    return;
  }
  QAbstractButton::mousePressEvent(event);
}

void MicButton::focusInEvent(QFocusEvent *event)
{
  QAbstractButton::focusInEvent(event);
  keyboardFocus_ = isKeyboardFocusReason(event->reason());
  update();
}

void MicButton::focusOutEvent(QFocusEvent *event)
{
  QAbstractButton::focusOutEvent(event);
  keyboardFocus_ = false;
  update();
}

AudioWaveWidget::AudioWaveWidget(QWidget *parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("audioWaveWidget"));
  setAttribute(Qt::WA_TransparentForMouseEvents);
  setFixedHeight(26);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  history_.fill(0.0, 36);
  timer_.setInterval(33);
  connect(&timer_, &QTimer::timeout, this, &AudioWaveWidget::tick);
  repaintOnThemeChange(this);
}

QSize AudioWaveWidget::sizeHint() const { return QSize(140, 26); }

void AudioWaveWidget::setActive(bool active)
{
  if (active_ == active) return;
  active_ = active;
  if (!active_) {
    level_ = 0.0;
    history_.fill(0.0);
  }
  updateTimer();
  update();
}

void AudioWaveWidget::setLevel(qreal level)
{
  level_ = qBound<qreal>(0.0, level, 1.0);
  if (!timer_.isActive()) update();
}

void AudioWaveWidget::updateTimer()
{
  if (active_ && isVisible() && uiAnimationsEnabled()) {
    if (!timer_.isActive()) timer_.start();
  } else {
    timer_.stop();
  }
}

void AudioWaveWidget::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  updateTimer();
}

void AudioWaveWidget::hideEvent(QHideEvent *event)
{
  timer_.stop();
  QWidget::hideEvent(event);
}

void AudioWaveWidget::tick()
{
  phase_ = (phase_ + 1) % 3600;
  if (history_.size() >= 36) history_.remove(0, history_.size() - 35);
  history_.append(level_);
  level_ *= 0.9;
  update();
}

void AudioWaveWidget::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const int bars = qMax(1, qMin(int(history_.size()), qMax(1, width() / 6)));
  const qreal barW = 3.0;
  const qreal gap = (width() - bars * barW) / qMax(1, bars - 1);
  const qreal centerY = height() / 2.0;
  const qreal maxH = height() - 4.0;
  for (int i = 0; i < bars; ++i) {
    const int hi = history_.size() - bars + i;
    const qreal raw = hi >= 0 ? history_.at(hi) : 0.0;
    const qreal motion = active_
        ? 0.10 + 0.10 * (0.5 + 0.5 * std::sin(phase_ * 0.22 + i * 0.55))
        : 0.0;
    const qreal amp = qBound<qreal>(0.0, qMax(raw, motion), 1.0);
    const qreal h = qMax<qreal>(2.0, amp * maxH);
    const qreal x = i * (barW + gap);
    const QRectF bar(x, centerY - h / 2.0, barW, h);
    const QColor color = mixColor(t.textMuted, t.violetHover, active_ ? 0.35 + 0.65 * amp : 0.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(bar, barW / 2.0, barW / 2.0);
  }
}

AudioDownloadBar::AudioDownloadBar(QWidget *parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("audioDownloadBar"));
  setFixedHeight(42);
  hide();
  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(34, 0, 8, 0);
  layout->setSpacing(6);
  label_ = new QLabel(this);
  label_->setFont(uiFont(12, QFont::Medium));
  label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  label_->setTextInteractionFlags(Qt::NoTextInteraction);
  layout->addWidget(label_, 1);
  close_ = new IconButton(QStringLiteral("close"), 11, this);
  close_->setObjectName(QStringLiteral("audioDownloadClose"));
  close_->setFixedSize(22, 22);
  close_->setToolTip(QStringLiteral("Close"));
  close_->setAccessibleName(QStringLiteral("Close download notification"));
  connect(close_, &QAbstractButton::clicked, this, &AudioDownloadBar::closeRequested);
  layout->addWidget(close_, 0, Qt::AlignVCenter);
  repaintOnThemeChange(this);
}

void AudioDownloadBar::setTextAndState(const QString &text, bool error, bool complete)
{
  error_ = error;
  complete_ = complete;
  label_->setText(text);
  label_->setAccessibleName(text);
  show();
  update();
}

void AudioDownloadBar::showProgress(qint64 received, qint64 total, const QString &fileName)
{
  progress_ = total > 0 ? qBound<qreal>(0.0, qreal(received) / qreal(total), 1.0) : 0.0;
  showProgressTrack_ = true;
  const QString percent = QString::number(qRound(progress_ * 100.0)) + QLatin1Char('%');
  QString text = QStringLiteral("Downloading TinyASR · %1 · %2 / %3")
                     .arg(percent, formatAudioBytes(received), formatAudioBytes(total));
  if (!fileName.isEmpty()) text = QStringLiteral("Downloading %1 · %2 · %3 / %4")
                                       .arg(fileName, percent, formatAudioBytes(received),
                                            formatAudioBytes(total));
  setTextAndState(text, false, false);
}

void AudioDownloadBar::showMessage(const QString &text, bool error, bool complete)
{
  showProgressTrack_ = complete;
  if (complete) progress_ = 1.0;
  setTextAndState(text, error, complete);
}

void AudioDownloadBar::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  const QColor border = error_ ? t.alpha(t.danger, 0.7)
      : complete_ ? t.alpha(t.violet, 0.7) : t.borderTertiary;
  painter.setPen(QPen(border, 1));
  painter.setBrush(t.bgElevated);
  painter.drawRoundedRect(r, 9, 9);
  const QColor iconColor = error_ ? t.danger : complete_ ? t.violetHover : t.violet;
  const QString icon = error_ ? QStringLiteral("alert")
      : complete_ ? QStringLiteral("check-circle") : QStringLiteral("download");
  paintIcon(painter, icon, QRectF(11, (height() - 15) / 2.0, 15, 15), iconColor, 1.6);
  if (label_) {
    const QColor textColor = error_ ? t.danger : t.textPrimary;
    QPalette palette = label_->palette();
    if (palette.color(QPalette::WindowText) != textColor) {
      palette.setColor(QPalette::WindowText, textColor);
      label_->setPalette(palette);
    }
  }
  if (showProgressTrack_) {
    const qreal trackY = height() - 6.5;
    const qreal trackX = 12;
    const qreal trackW = width() - 24;
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.fillTertiary);
    painter.drawRoundedRect(QRectF(trackX, trackY, trackW, 3), 1.5, 1.5);
    if (progress_ > 0.0) {
      painter.setBrush(error_ ? t.danger : t.violet);
      painter.drawRoundedRect(QRectF(trackX, trackY, trackW * qBound<qreal>(0.0, progress_, 1.0), 3),
                              1.5, 1.5);
    }
  }
}

bool showAudioSetupDialog(QWidget *parent, const HardwareInfo &hardware,
                          const AudioPreferences &preferences, bool installed,
                          bool downloading, qreal downloadProgress,
                          AudioSetupResult *result)
{
  AudioSetupResult local;
  if (!result) result = &local;
  *result = AudioSetupResult{};
  QWidget *host = parent ? (parent->window() ? parent->window() : parent) : nullptr;
  if (!host) return false;

  auto *dialog = new GlassDialog(host);
  dialog->setCardWidth(560);
  dialog->setObjectName(QStringLiteral("audioSetupDialog"));
  dialog->setTitle(QStringLiteral("Enable voice input with TinyASR"));
  dialog->setDescription(QStringLiteral(
      "TinyASR is a lightweight on-device speech recognition model from Telegram Messenger. "
      "It downloads once and then transcribes your microphone locally — audio never leaves this device."));

  auto *content = new QWidget(dialog);
  content->setMinimumWidth(500);
  auto *layout = new QVBoxLayout(content);
  layout->setContentsMargins(0, 4, 0, 0);
  layout->setSpacing(9);

  auto *links = new QLabel(
      QStringLiteral("<a href=\"%1\">Hugging Face model page</a> &nbsp;·&nbsp; "
                     "<a href=\"%2\">GitHub</a> &nbsp;·&nbsp; %3")
          .arg(tinyAsrModelPageUrl(), tinyAsrModelRepoUrl(), tinyAsrLicenseLabel()),
      content);
  links->setOpenExternalLinks(true);
  links->setTextFormat(Qt::RichText);
  links->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
  links->setFont(uiFont(11));
  {
    QPalette palette = links->palette();
    palette.setColor(QPalette::WindowText, theme().textSecondary);
    palette.setColor(QPalette::Link, theme().violetHover);
    links->setPalette(palette);
  }
  layout->addWidget(links);

  auto *modelTitle = new QLabel(QStringLiteral("MODEL"), content);
  modelTitle->setFont(uiFont(10, QFont::DemiBold));
  {
    QPalette palette = modelTitle->palette();
    palette.setColor(QPalette::WindowText, theme().textMuted);
    modelTitle->setPalette(palette);
  }
  layout->addWidget(modelTitle);

  auto *packRow = new QHBoxLayout;
  packRow->setContentsMargins(0, 0, 0, 0);
  packRow->setSpacing(8);
  auto *packLabel = mutedText(QStringLiteral("Language pack"), content, 11);
  packLabel->setFixedWidth(108);
  auto *packCombo = new QComboBox(content);
  packCombo->setObjectName(QStringLiteral("audioModelPackCombo"));
  packCombo->setFont(uiFont(12));
  packCombo->setStyleSheet(comboStyle());
  packCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  for (const TinyAsrPack &pack : tinyAsrPacks()) {
    packCombo->addItem(QStringLiteral("%1 — %2").arg(pack.title, formatAudioBytes(pack.compressedBytes)),
                       pack.id);
  }
  const int prefPackIndex = packCombo->findData(preferences.packId);
  packCombo->setCurrentIndex(prefPackIndex >= 0 ? prefPackIndex : 0);
  packRow->addWidget(packLabel);
  packRow->addWidget(packCombo, 1);
  layout->addLayout(packRow);

  auto *langRow = new QHBoxLayout;
  langRow->setContentsMargins(0, 0, 0, 0);
  langRow->setSpacing(8);
  auto *langLabel = mutedText(QStringLiteral("Spoken language"), content, 11);
  langLabel->setFixedWidth(108);
  auto *languageCombo = new QComboBox(content);
  languageCombo->setObjectName(QStringLiteral("audioLanguageCombo"));
  languageCombo->setFont(uiFont(12));
  languageCombo->setStyleSheet(comboStyle());
  languageCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  langRow->addWidget(langLabel);
  langRow->addWidget(languageCombo, 1);
  layout->addLayout(langRow);

  auto *sizeLabel = mutedText(QString(), content, 11);
  sizeLabel->setObjectName(QStringLiteral("audioModelSizeLabel"));
  layout->addWidget(sizeLabel);

  auto *hardwareTitle = new QLabel(QStringLiteral("DETECTED HARDWARE"), content);
  hardwareTitle->setFont(uiFont(10, QFont::DemiBold));
  {
    QPalette palette = hardwareTitle->palette();
    palette.setColor(QPalette::WindowText, theme().textMuted);
    hardwareTitle->setPalette(palette);
  }
  layout->addSpacing(2);
  layout->addWidget(hardwareTitle);
  auto *hardwareLabel = mutedText(
      QStringList{hardware.cpuSummary(), hardware.memorySummary()}.join(QStringLiteral(" · ")),
      content, 11);
  hardwareLabel->setObjectName(QStringLiteral("audioHardwareLabel"));
  layout->addWidget(hardwareLabel);
  auto *gpuLabel = mutedText(QStringLiteral("GPU: %1").arg(hardware.gpuSummary()), content, 11);
  gpuLabel->setObjectName(QStringLiteral("audioGpuLabel"));
  layout->addWidget(gpuLabel);
  if (!hardware.gpuDetected || !tinyAsrGpuSupported()) {
    auto *note = mutedText(
        hardware.gpuDetected
            ? QStringLiteral("TinyASR upstream currently runs on CPU SIMD only. GPU and Hybrid modes "
                             "are selectable and will use the CPU fallback with clear status.")
            : QStringLiteral("No GPU was detected on this machine. TinyASR runs on CPU SIMD."),
        content, 10.5);
    note->setObjectName(QStringLiteral("audioHardwareNote"));
    layout->addWidget(note);
  }

  auto *computeTitle = new QLabel(QStringLiteral("COMPUTE MODE"), content);
  computeTitle->setFont(uiFont(10, QFont::DemiBold));
  {
    QPalette palette = computeTitle->palette();
    palette.setColor(QPalette::WindowText, theme().textMuted);
    computeTitle->setPalette(palette);
  }
  layout->addSpacing(2);
  layout->addWidget(computeTitle);

  QVector<ComputeOptionRow *> modeRows;
  ComputeMode selectedMode = computeModeFromKey(preferences.computeMode);
  for (ComputeMode mode : {ComputeMode::Cpu, ComputeMode::Gpu, ComputeMode::Hybrid}) {
    auto *row = new ComputeOptionRow(mode, computeModeLabel(mode),
                                     computeModeDescription(mode, hardware), content);
    row->setChecked(mode == selectedMode);
    QObject::connect(row, &QAbstractButton::clicked, content, [row, &modeRows, &selectedMode] {
      selectedMode = computeModeFromKey(row->objectName().section(QLatin1Char('_'), 1));
      for (ComputeOptionRow *other : modeRows) other->setChecked(other == row);
    });
    modeRows.append(row);
    layout->addWidget(row);
  }

  auto *statusLabel = mutedText(QString(), content, 11);
  statusLabel->setObjectName(QStringLiteral("audioSetupStatusLabel"));
  statusLabel->hide();
  layout->addWidget(statusLabel);

  auto *cancel = new GlassButton(downloading ? QStringLiteral("Close") : QStringLiteral("Not now"), dialog);
  auto *accept = new GlassButton(QStringLiteral("Download & install"), dialog);
  accept->setObjectName(QStringLiteral("audioSetupAccept"));
  cancel->setObjectName(QStringLiteral("audioSetupCancel"));
  accept->setPrimary(true);
  dialog->setActions({cancel, accept});
  dialog->setControlled(true);
  QObject::connect(dialog, &GlassDialog::openChangeRequested, dialog, &GlassDialog::setOpen);

  auto refreshModelInfo = [&] {
    const QString packId = packCombo->currentData().toString();
    const TinyAsrPack *pack = findTinyAsrPack(packId);
    const QString previousLanguage = languageCombo->currentData().toString();
    languageCombo->blockSignals(true);
    languageCombo->clear();
    if (pack) {
      for (const ModelLanguage &lang : pack->languages)
        languageCombo->addItem(lang.name + QStringLiteral(" (") + lang.code + QLatin1Char(')'), lang.code);
    }
    const int langIndex = languageCombo->findData(
        packId == preferences.packId ? preferences.language : previousLanguage);
    languageCombo->setCurrentIndex(langIndex >= 0 ? langIndex : 0);
    languageCombo->blockSignals(false);
    const qint64 total = tinyAsrInstallDownloadBytes(packId);
    const bool packInstalled = isTinyAsrPackInstalled(packId) && isTinyAsrRuntimeInstalled();
    sizeLabel->setText(
        QStringLiteral("Download: %1 (model %2 + VAD, punctuation and language ID %3) · "
                       "stored locally in %4")
            .arg(formatAudioBytes(total), formatAudioBytes(tinyAsrPackDownloadBytes(packId)),
                 formatAudioBytes(tinyAsrSupportDownloadBytes()), audioDataDir()));
    if (packInstalled && !downloading) {
      accept->setText(QStringLiteral("Save settings"));
      accept->setEnabled(true);
      statusLabel->setText(QStringLiteral("Installed — TinyASR is ready for offline dictation."));
      statusLabel->show();
    } else if (downloading) {
      accept->setText(QStringLiteral("Downloading… %1%").arg(qRound(downloadProgress * 100.0)));
      accept->setEnabled(false);
      statusLabel->setText(QStringLiteral("Download in progress — close this dialog to let it continue."));
      statusLabel->show();
    } else {
      accept->setText(QStringLiteral("Download & install"));
      accept->setEnabled(true);
      statusLabel->hide();
    }
  };
  QObject::connect(packCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), content,
                   [&refreshModelInfo](int) { refreshModelInfo(); });
  refreshModelInfo();
  if (downloading) {
    accept->setEnabled(false);
    accept->setText(QStringLiteral("Downloading… %1%").arg(qRound(downloadProgress * 100.0)));
    statusLabel->setText(QStringLiteral("Download in progress — close this dialog to let it continue."));
    statusLabel->show();
  } else if (installed) {
    accept->setText(QStringLiteral("Save settings"));
  }
  dialog->setContentWidget(content);

  QObject::connect(cancel, &QAbstractButton::clicked, dialog, [dialog] {
    dialog->setProperty("audioAccepted", false);
    dialog->setOpen(false);
  });
  QObject::connect(accept, &QAbstractButton::clicked, dialog, [dialog, packCombo, languageCombo, &selectedMode] {
    dialog->setProperty("audioAccepted", true);
    dialog->setProperty("audioPack", packCombo->currentData().toString());
    dialog->setProperty("audioLanguage", languageCombo->currentData().toString());
    dialog->setProperty("audioMode", computeModeKey(selectedMode));
    dialog->setOpen(false);
  });

  QEventLoop loop;
  QObject::connect(dialog, &GlassDialog::openChanged, &loop, [&loop](bool open) {
    if (!open) QTimer::singleShot(170, &loop, &QEventLoop::quit);
  });
  QObject::connect(dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
  dialog->setOpen(true);
  loop.exec();
  result->accepted = dialog->property("audioAccepted").toBool();
  if (result->accepted) {
    result->preferences.packId = dialog->property("audioPack").toString();
    result->preferences.language = dialog->property("audioLanguage").toString();
    result->preferences.computeMode = dialog->property("audioMode").toString();
    result->preferences.accepted = true;
  }
  dialog->deleteLater();
  return result->accepted;
}

} // namespace lazycoder::audio

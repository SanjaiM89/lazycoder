#include "ui/usagelimitbar.h"
#include "ui/glass_surfaces.h"

#include "core/theme.h"
#include "core/usagelimit.h"
#include "ui/widgets.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

namespace lazycoder {

UsageLimitBar::UsageLimitBar(QWidget *parent) : QWidget(parent)
{
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  repaintOnThemeChange(this);

  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(12, 9, 8, 9);
  layout->setSpacing(10);

  chip_ = new IconChip(QStringLiteral("clock"), ChipTone::Warning, 24, this);
  layout->addWidget(chip_, 0, Qt::AlignVCenter);

  auto *textHost = new QWidget(this);
  auto *textLayout = new QVBoxLayout(textHost);
  textLayout->setContentsMargins(0, 0, 0, 0);
  textLayout->setSpacing(1);
  title_ = new QLabel(QStringLiteral("Usage limit reached"), textHost);
  title_->setFont(uiFont(12, QFont::DemiBold));
  {
    QPalette palette;
    palette.setColor(QPalette::WindowText, theme().textPrimary);
    title_->setPalette(palette);
  }
  detail_ = new QLabel(textHost);
  detail_->setFont(uiFont(11));
  {
    QPalette palette;
    palette.setColor(QPalette::WindowText, theme().textSecondary);
    detail_->setPalette(palette);
  }
  textLayout->addWidget(title_);
  textLayout->addWidget(detail_);
  layout->addWidget(textHost, 1, Qt::AlignVCenter);

  resume_ = new PillButton(QStringLiteral("Resume at reset"), QString(), this);
  resume_->setToolTip(QStringLiteral("Automatically continue this task when the usage window resets"));
  connect(resume_, &QAbstractButton::clicked, this, [this] {
    if (onResumeToggled) onResumeToggled();
  });
  layout->addWidget(resume_, 0, Qt::AlignVCenter);

  snooze_ = new PillButton(QStringLiteral("Snooze until reset"), QString(), this);
  snooze_->setToolTip(QStringLiteral("Hide this reminder until the usage window resets"));
  connect(snooze_, &QAbstractButton::clicked, this, [this] {
    if (onSnoozeToggled) onSnoozeToggled();
  });
  layout->addWidget(snooze_, 0, Qt::AlignVCenter);

  dismiss_ = new IconButton(QStringLiteral("x"), 11, this);
  dismiss_->setFixedSize(24, 24);
  dismiss_->setRadius(6);
  dismiss_->setToolTip(QStringLiteral("Dismiss"));
  connect(dismiss_, &QAbstractButton::clicked, this, [this] {
    if (onDismissed) onDismissed();
  });
  layout->addWidget(dismiss_, 0, Qt::AlignVCenter);

  hide();
}

void UsageLimitBar::present(const QString &message, qint64 resetAtMs, qint64 nowMs)
{
  message_ = message;
  resetAtMs_ = resetAtMs;
  autoResume_ = false;
  snoozed_ = false;
  setToolTip(message);
  refresh(nowMs);
  show();
}

void UsageLimitBar::setAutoResume(bool on)
{
  autoResume_ = on;
  refresh(QDateTime::currentMSecsSinceEpoch());
}

void UsageLimitBar::setSnoozed(bool on)
{
  snoozed_ = on;
  refresh(QDateTime::currentMSecsSinceEpoch());
}

void UsageLimitBar::refresh(qint64 nowMs)
{
  const bool hasReset = resetAtMs_ > 0;
  const bool passed = hasReset && resetAtMs_ <= nowMs;
  QString detail = usageResetDescription(resetAtMs_, nowMs);
  if (autoResume_ && !passed) detail += QStringLiteral(" · auto-resume on");
  if (snoozed_ && !passed) detail += QStringLiteral(" · snoozed");
  detail_->setText(detail);

  resume_->setVisible(hasReset);
  snooze_->setVisible(hasReset);
  resume_->setText(autoResume_ ? QStringLiteral("Cancel auto-resume")
                               : (passed ? QStringLiteral("Resume now")
                                         : QStringLiteral("Resume at reset")));
  resume_->setCheckedLook(autoResume_);
  snooze_->setText(snoozed_ ? QStringLiteral("Wake now") : QStringLiteral("Snooze until reset"));
  snooze_->setCheckedLook(snoozed_);
  snooze_->setEnabled(snoozed_ || !passed);
}

void UsageLimitBar::clear()
{
  message_.clear();
  resetAtMs_ = 0;
  autoResume_ = false;
  snoozed_ = false;
  hide();
}

void UsageLimitBar::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  if (backdrop::surface(this, painter, bounds, 10, backdrop::Level::Card)) {
    painter.setPen(QPen(t.alpha(t.warning, 0.40), 1));
    painter.setBrush(t.alpha(t.warning, t.dark ? 0.09 : 0.14));
    painter.drawRoundedRect(bounds, 10, 10);
    return;
  }
  painter.setPen(QPen(t.alpha(t.warning, 0.40), 1));
  painter.setBrush(t.alpha(t.warning, t.dark ? 0.09 : 0.14));
  painter.drawRoundedRect(bounds, 10, 10);
}

} // namespace lazycoder

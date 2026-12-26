#pragma once

#include "agent/skillrequirements.h"

#include <QObject>
#include <QString>

namespace lazycoder {

// App-wide background installer for skill requirements. Only one installation
// runs at a time. It keeps running when the Settings dialog is closed and
// emits finished() so the main window can show a toast/desktop notification.
class SkillInstallManager : public QObject {
  Q_OBJECT

public:
  static SkillInstallManager *instance();

  bool isInstalling() const { return installing_; }
  QString currentLabel() const { return label_; }
  QString currentProgress() const { return progress_; }
  bool start(const SkillInstallPlan &plan, const QString &label);

signals:
  void installingChanged(bool installing);
  void progressChanged(const QString &step);
  void finished(const QString &label, bool ok, const QString &message, const QString &log);

private:
  explicit SkillInstallManager(QObject *parent = nullptr);

  bool installing_ = false;
  QString label_;
  QString progress_;
};

} // namespace lazycoder

#include "agent/skillinstallmanager.h"

#include <QFutureWatcher>
#include <QMetaObject>
#include <QtConcurrent/QtConcurrentRun>

namespace lazycoder {

SkillInstallManager *SkillInstallManager::instance()
{
  static SkillInstallManager manager;
  return &manager;
}

SkillInstallManager::SkillInstallManager(QObject *parent) : QObject(parent) {}

bool SkillInstallManager::start(const SkillInstallPlan &plan, const QString &label)
{
  if (installing_ || plan.isEmpty()) return false;
  installing_ = true;
  label_ = label;
  progress_ = QStringLiteral("Starting installation…");
  emit installingChanged(true);
  emit progressChanged(progress_);

  auto *watcher = new QFutureWatcher<SkillRequirementInstallResult>(this);
  connect(watcher, &QFutureWatcher<SkillRequirementInstallResult>::finished, this,
          [this, watcher] {
            const SkillRequirementInstallResult result = watcher->result();
            watcher->deleteLater();
            const QString finishedLabel = label_;
            installing_ = false;
            label_.clear();
            progress_.clear();
            emit installingChanged(false);
            emit finished(finishedLabel, result.ok, result.message, result.log);
          });

  SkillInstallManager *self = this;
  watcher->setFuture(QtConcurrent::run([plan, self] {
    return installSkillRequirements(plan, [self](const QString &step) {
      QMetaObject::invokeMethod(
          self,
          [self, step] {
            if (!self->installing_) return;
            self->progress_ = step + QStringLiteral("…");
            emit self->progressChanged(self->progress_);
          },
          Qt::QueuedConnection);
    });
  }));
  return true;
}

} // namespace lazycoder

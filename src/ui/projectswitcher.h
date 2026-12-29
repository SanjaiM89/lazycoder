// Workspace switcher popup: a searchable list of known workspaces with the
// current one checked, plus an add-workspace action and list editing
// (reveal / remove). Modelled on the DeepSeek Harness workspace picker.
#pragma once

#include <QDialog>
#include <QStringList>

class QLabel;
class QLineEdit;
class QListWidget;

namespace lazycoder {

class ProjectSwitcher : public QDialog {
  Q_OBJECT
public:
  ProjectSwitcher(const QStringList &projects, const QString &current,
                  QWidget *parent = nullptr);

  // Path of the row selected when the dialog was accepted.
  QString chosen() const;
  // True when the user asked for a new workspace folder instead of a row.
  bool wantsAddWorkspace() const { return addRequested_; }
  // Workspaces removed from the list while the popup was open; the owner
  // persists the new recent list even when the popup was then dismissed.
  QStringList removed() const { return removed_; }

protected:
  void paintEvent(QPaintEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void filter(const QString &text);

  QLineEdit *search_ = nullptr;
  QListWidget *list_ = nullptr;
  QLabel *noResults_ = nullptr;
  bool addRequested_ = false;
  QStringList removed_;
};

} // namespace lazycoder

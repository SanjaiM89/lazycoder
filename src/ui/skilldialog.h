// Approval dialog for drafted/updated skills (Part 7): shows the draft as a
// diff against the current SKILL.md, lets the user edit it, lints live, and
// installs only when an explicit Save button is clicked.
#pragma once

#include "agent/skilldraft.h"

#include <QDialog>
#include <QStringList>

class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace lazycoder {

class SkillDraftDialog : public QDialog {
  Q_OBJECT
public:
  explicit SkillDraftDialog(QWidget *parent = nullptr);

  void setDraft(const SkillDraft &draft, const QString &originalBody,
                const QString &workspaceRoot, const QStringList &disabledSkills = {},
                const QString &heading = {}, const QString &note = {});
  QString currentBody() const;
  void setEditorText(const QString &body);
  SkillInstallResult installResult() const { return result_; }

signals:
  void installed(const QString &name);

private:
  void refreshDiff();
  void refreshLint();
  void saveTo(const QString &scope);

  QLabel *titleLabel_ = nullptr;
  QLabel *hintLabel_ = nullptr;
  QPlainTextEdit *diff_ = nullptr;
  QPlainTextEdit *editor_ = nullptr;
  QLabel *lintLabel_ = nullptr;
  QPushButton *autoFix_ = nullptr;
  QPushButton *cancel_ = nullptr;
  QPushButton *saveProject_ = nullptr;
  QPushButton *saveGlobal_ = nullptr;

  SkillDraft draft_;
  QString originalBody_;
  QString workspaceRoot_;
  QStringList disabledSkills_;
  QString note_;
  SkillInstallResult result_;
};

} // namespace lazycoder

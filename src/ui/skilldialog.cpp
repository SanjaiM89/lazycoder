#include "ui/skilldialog.h"

#include "core/diff.h"
#include "core/paths.h"
#include "core/theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace lazycoder {

SkillDraftDialog::SkillDraftDialog(QWidget *parent) : QDialog(parent)
{
  setObjectName(QStringLiteral("skillDraftDialog"));
  setWindowTitle(QStringLiteral("Save as skill"));
  resize(900, 760);
  setMinimumSize(620, 520);

  const Theme &t = ThemeManager::instance().theme();
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(18, 16, 18, 16);
  layout->setSpacing(8);

  titleLabel_ = new QLabel(QStringLiteral("Draft skill"), this);
  titleLabel_->setObjectName(QStringLiteral("skillDialogTitle"));
  titleLabel_->setFont(uiFont(15, QFont::DemiBold));
  layout->addWidget(titleLabel_);

  hintLabel_ = new QLabel(
      QStringLiteral("Review the diff, edit SKILL.md if needed, then choose where to save. "
                     "Nothing is installed or changed until you click a Save button. "
                     "Saving registers the skill with OpenCode."),
      this);
  hintLabel_->setObjectName(QStringLiteral("skillDialogHint"));
  hintLabel_->setWordWrap(true);
  hintLabel_->setStyleSheet(QStringLiteral("color:%1;font-size:12px;").arg(t.textSecondary.name()));
  layout->addWidget(hintLabel_);

  auto *diffTitle = new QLabel(QStringLiteral("Diff vs current skill"), this);
  diffTitle->setFont(uiFont(11, QFont::DemiBold));
  diffTitle->setStyleSheet(QStringLiteral("color:%1;").arg(t.textTertiary.name()));
  layout->addWidget(diffTitle);

  diff_ = new QPlainTextEdit(this);
  diff_->setObjectName(QStringLiteral("skillDiffView"));
  diff_->setReadOnly(true);
  diff_->setLineWrapMode(QPlainTextEdit::NoWrap);
  diff_->setFont(codeFont(12));
  diff_->setMaximumHeight(220);
  diff_->setStyleSheet(QStringLiteral("QPlainTextEdit{background:%1;color:%2;"
                                      "border:1px solid %3;border-radius:6px;padding:6px;}")
                           .arg(t.codeBg.name(), t.textPrimary.name(), t.border.name()));
  layout->addWidget(diff_);

  auto *editorTitle = new QLabel(QStringLiteral("Editable SKILL.md"), this);
  editorTitle->setFont(uiFont(11, QFont::DemiBold));
  editorTitle->setStyleSheet(QStringLiteral("color:%1;").arg(t.textTertiary.name()));
  layout->addWidget(editorTitle);

  editor_ = new QPlainTextEdit(this);
  editor_->setObjectName(QStringLiteral("skillDraftEditor"));
  editor_->setFont(codeFont(12));
  editor_->setLineWrapMode(QPlainTextEdit::NoWrap);
  editor_->setStyleSheet(QStringLiteral("QPlainTextEdit{background:%1;color:%2;"
                                        "border:1px solid %3;border-radius:6px;padding:6px;}")
                             .arg(t.codeBg.name(), t.textPrimary.name(), t.border.name()));
  layout->addWidget(editor_, 1);

  lintLabel_ = new QLabel(this);
  lintLabel_->setObjectName(QStringLiteral("skillLintLabel"));
  lintLabel_->setWordWrap(true);
  lintLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(lintLabel_);

  auto *buttons = new QHBoxLayout;
  buttons->setSpacing(8);
  autoFix_ = new QPushButton(QStringLiteral("Auto-fix paths & secrets"), this);
  autoFix_->setObjectName(QStringLiteral("skillAutoFixButton"));
  connect(autoFix_, &QPushButton::clicked, this, [this] {
    setEditorText(sanitizeSkillBody(currentBody(), workspaceRoot_));
  });
  buttons->addWidget(autoFix_);
  buttons->addStretch(1);
  cancel_ = new QPushButton(QStringLiteral("Cancel"), this);
  cancel_->setObjectName(QStringLiteral("skillCancelButton"));
  connect(cancel_, &QPushButton::clicked, this, &QDialog::reject);
  buttons->addWidget(cancel_);
  saveProject_ = new QPushButton(QStringLiteral("Save to project"), this);
  saveProject_->setObjectName(QStringLiteral("skillSaveProjectButton"));
  connect(saveProject_, &QPushButton::clicked, this,
          [this] { saveTo(QStringLiteral("project")); });
  buttons->addWidget(saveProject_);
  saveGlobal_ = new QPushButton(QStringLiteral("Save globally"), this);
  saveGlobal_->setObjectName(QStringLiteral("skillSaveGlobalButton"));
  saveGlobal_->setDefault(true);
  connect(saveGlobal_, &QPushButton::clicked, this,
          [this] { saveTo(QStringLiteral("global")); });
  buttons->addWidget(saveGlobal_);
  layout->addLayout(buttons);

  connect(editor_, &QPlainTextEdit::textChanged, this, [this] {
    refreshDiff();
    refreshLint();
  });
}

void SkillDraftDialog::setDraft(const SkillDraft &draft, const QString &originalBody,
                                const QString &workspaceRoot, const QStringList &disabledSkills,
                                const QString &heading, const QString &note)
{
  draft_ = draft;
  originalBody_ = originalBody;
  workspaceRoot_ = workspaceRoot;
  disabledSkills_ = disabledSkills;
  note_ = note;
  result_ = {};
  const QString title = heading.trimmed().isEmpty()
      ? (draft.name.isEmpty() ? QStringLiteral("Save as skill")
                              : QStringLiteral("Draft skill: %1").arg(draft.name))
      : heading;
  titleLabel_->setText(title);
  setWindowTitle(heading.trimmed().isEmpty() ? QStringLiteral("Save as skill") : heading);
  if (workspaceRoot_.trimmed().isEmpty()) {
    hintLabel_->setText(
        QStringLiteral("Review the diff, edit SKILL.md if needed, then save. Open a project to "
                       "save a project skill; global skills work everywhere. Nothing is installed "
                       "or changed until you click a Save button."));
  } else {
    hintLabel_->setText(
        QStringLiteral("Review the diff, edit SKILL.md if needed, then save globally or to the "
                       "project (%1/.lazycoder/skills). Nothing is installed or changed until you "
                       "click a Save button. Saving registers the skill with OpenCode.")
            .arg(workspaceRoot_));
  }
  editor_->setPlainText(draft.body);
  refreshDiff();
  refreshLint();
}

QString SkillDraftDialog::currentBody() const
{
  return editor_ ? editor_->toPlainText() : QString();
}

void SkillDraftDialog::setEditorText(const QString &body)
{
  if (!editor_) return;
  editor_->setPlainText(body);
}

void SkillDraftDialog::refreshDiff()
{
  if (!diff_) return;
  const QString current = currentBody();
  const DiffRows rows = computeDiffRows(originalBody_, current);
  bool changed = false;
  for (const DiffRow &row : rows.rows) {
    if (row.type != QLatin1Char(' ')) {
      changed = true;
      break;
    }
  }
  if (!changed && originalBody_ == current) {
    diff_->setPlainText(originalBody_.trimmed().isEmpty()
                            ? QStringLiteral("Nothing to preview yet — write SKILL.md below.")
                            : QStringLiteral("No changes from the current SKILL.md yet."));
    return;
  }
  QStringList lines;
  lines << QStringLiteral("@@ draft vs current (+%1 -%2) @@")
               .arg(rows.additions)
               .arg(rows.deletions);
  for (const DiffRow &row : rows.rows) {
    QString prefix = QStringLiteral("  ");
    if (row.type == QLatin1Char('+')) prefix = QStringLiteral("+ ");
    else if (row.type == QLatin1Char('-')) prefix = QStringLiteral("- ");
    lines << prefix + row.text;
  }
  if (rows.truncated) lines << QStringLiteral("… diff truncated (file is very large)");
  diff_->setPlainText(lines.join(QLatin1Char('\n')));
}

void SkillDraftDialog::refreshLint()
{
  if (!lintLabel_) return;
  const Theme &t = ThemeManager::instance().theme();
  const SkillLint lint = lintSkillBody(currentBody(), workspaceRoot_);
  lintLabel_->setProperty("lintOk", lint.ok());
  if (lint.ok()) {
    if (lint.warnings.isEmpty()) {
      lintLabel_->setText(QStringLiteral("Ready to save."));
      lintLabel_->setStyleSheet(QStringLiteral("color:%1;font-size:11px;").arg(t.success.name()));
    } else {
      lintLabel_->setText(QStringLiteral("Ready to save, with warnings: ")
                          + lint.warnings.join(QStringLiteral(" ")));
      lintLabel_->setStyleSheet(QStringLiteral("color:%1;font-size:11px;").arg(t.warning.name()));
    }
  } else {
    lintLabel_->setText(QStringLiteral("Fix before saving: ")
                        + lint.errors.join(QStringLiteral(" "))
                        + (lint.warnings.isEmpty()
                               ? QString()
                               : QStringLiteral(" Warnings: ") + lint.warnings.join(QStringLiteral(" "))));
    lintLabel_->setStyleSheet(QStringLiteral("color:%1;font-size:11px;").arg(t.danger.name()));
  }
  if (saveGlobal_) saveGlobal_->setEnabled(lint.ok());
  if (saveProject_)
    saveProject_->setEnabled(lint.ok() && !workspaceRoot_.trimmed().isEmpty());
  if (autoFix_) autoFix_->setEnabled(true);
}

void SkillDraftDialog::saveTo(const QString &scope)
{
  const QString body = currentBody();
  SkillInstallResult result = installSkillDraft(body, scope, workspaceRoot_, disabledSkills_,
                                                /*approved=*/true, note_);
  if (!result.ok) {
    lintLabel_->setText(QStringLiteral("Could not save: ") + result.error);
    lintLabel_->setProperty("lintOk", false);
    lintLabel_->setStyleSheet(QStringLiteral("color:%1;font-size:11px;")
                                  .arg(ThemeManager::instance().theme().danger.name()));
    return;
  }
  result_ = result;
  emit installed(result.name);
  accept();
}

} // namespace lazycoder

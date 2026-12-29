// Small blocking helpers that present the standard message/input prompts
// through GlassDialog instead of native-looking QMessageBox/QInputDialog.
// They mirror the QMessageBox::question / warning / QInputDialog::getText
// semantics used across the UI (nested event loop until answered).
#pragma once

#include "ui/glassbutton.h"
#include "ui/glassdialog.h"
#include "ui/widgets.h"

#include <QEventLoop>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

namespace lazycoder {

namespace detail {

inline QWidget *glassHost(QWidget *parent)
{
  if (!parent) return nullptr;
  QWidget *w = parent->window();
  return w ? w : parent;
}

inline bool runGlassPrompt(GlassDialog *dialog)
{
  dialog->setControlled(true);
  QObject::connect(dialog, &GlassDialog::openChangeRequested, dialog, &GlassDialog::setOpen);
  bool accepted = false;
  dialog->setProperty("glassAccepted", false);
  QEventLoop loop;
  QObject::connect(dialog, &GlassDialog::openChanged, &loop, [&loop](bool open) {
    if (!open) QTimer::singleShot(170, &loop, &QEventLoop::quit);
  });
  QObject::connect(dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
  dialog->setOpen(true);
  loop.exec();
  accepted = dialog->property("glassAccepted").toBool();
  dialog->deleteLater();
  return accepted;
}

} // namespace detail

// Confirm/Cancel prompt. Returns true when the confirm button is clicked.
inline bool glassConfirm(QWidget *parent, const QString &title, const QString &description,
                         const QString &confirmLabel, bool destructive = false,
                         const QString &cancelLabel = QStringLiteral("Cancel"))
{
  QWidget *host = detail::glassHost(parent);
  if (!host) return false;
  auto *dialog = new GlassDialog(host);
  dialog->setTitle(title);
  dialog->setDescription(description);
  auto *cancel = new GlassButton(cancelLabel, dialog);
  auto *confirm = new GlassButton(confirmLabel, dialog);
  confirm->setDestructive(destructive);
  if (!destructive) confirm->setPrimary(true);
  dialog->setActions({cancel, confirm});
  QObject::connect(cancel, &QAbstractButton::clicked, dialog, [dialog] {
    dialog->setProperty("glassAccepted", false);
    dialog->setOpen(false);
  });
  QObject::connect(confirm, &QAbstractButton::clicked, dialog, [dialog] {
    dialog->setProperty("glassAccepted", true);
    dialog->setOpen(false);
  });
  return detail::runGlassPrompt(dialog);
}

// Informational/alert prompt with a single OK action.
inline void glassAlert(QWidget *parent, const QString &title, const QString &description,
                       const QString &okLabel = QStringLiteral("OK"))
{
  QWidget *host = detail::glassHost(parent);
  if (!host) return;
  auto *dialog = new GlassDialog(host);
  dialog->setTitle(title);
  dialog->setDescription(description);
  auto *ok = new GlassButton(okLabel, dialog);
  ok->setPrimary(true);
  dialog->setActions({ok});
  QObject::connect(ok, &QAbstractButton::clicked, dialog, [dialog] {
    dialog->setProperty("glassAccepted", true);
    dialog->setOpen(false);
  });
  detail::runGlassPrompt(dialog);
}

// Single-line text prompt. Mirrors QInputDialog::getText(..., &ok). When
// `password` is true the field uses Password echo mode.
inline QString glassGetText(QWidget *parent, const QString &title, const QString &label,
                            const QString &initial = QString(), bool *ok = nullptr,
                            bool password = false)
{
  if (ok) *ok = false;
  QWidget *host = detail::glassHost(parent);
  if (!host) return QString();
  auto *dialog = new GlassDialog(host);
  dialog->setTitle(title);
  dialog->setDescription(label);
  auto *content = new QWidget(dialog);
  auto *layout = new QVBoxLayout(content);
  layout->setContentsMargins(0, 0, 0, 0);
  auto *edit = new QLineEdit(content);
  edit->setText(initial);
  edit->setFont(uiFont(13));
  edit->setMinimumWidth(280);
  if (password) edit->setEchoMode(QLineEdit::Password);
  applySearchFieldStyle(edit);
  layout->addWidget(edit);
  dialog->setContentWidget(content);
  auto *cancel = new GlassButton(QStringLiteral("Cancel"), dialog);
  auto *accept = new GlassButton(QStringLiteral("OK"), dialog);
  accept->setPrimary(true);
  dialog->setActions({cancel, accept});
  QObject::connect(dialog, &GlassDialog::openChanged, edit, [edit](bool open) {
    if (open) {
      edit->setFocus(Qt::OtherFocusReason);
      edit->selectAll();
    }
  });
  QObject::connect(cancel, &QAbstractButton::clicked, dialog, [dialog] {
    dialog->setProperty("glassAccepted", false);
    dialog->setOpen(false);
  });
  QObject::connect(accept, &QAbstractButton::clicked, dialog, [dialog] {
    dialog->setProperty("glassAccepted", true);
    dialog->setOpen(false);
  });
  QObject::connect(edit, &QLineEdit::returnPressed, accept, &QAbstractButton::click);
  const bool accepted = detail::runGlassPrompt(dialog);
  if (accepted && ok) *ok = true;
  return accepted ? edit->text() : QString();
}

// Confirmation that requires an explicit acknowledgement toggle before the
// confirm action enables (full access, risky permissions).
inline bool glassConfirmAck(QWidget *parent, const QString &title, const QString &description,
                            const QString &ackLabel, const QString &confirmLabel,
                            bool destructive = false)
{
  QWidget *host = detail::glassHost(parent);
  if (!host) return false;
  auto *dialog = new GlassDialog(host);
  dialog->setTitle(title);
  dialog->setDescription(description);
  auto *content = new QWidget(dialog);
  auto *layout = new QHBoxLayout(content);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(10);
  auto *toggle = new ToggleSwitch(content);
  toggle->setObjectName(QStringLiteral("glassAckToggle"));
  toggle->setAccessibleName(ackLabel);
  auto *label = new QLabel(ackLabel, content);
  label->setFont(uiFont(12));
  label->setWordWrap(true);
  QPalette palette;
  palette.setColor(QPalette::WindowText, theme().textSecondary);
  label->setPalette(palette);
  layout->addWidget(toggle, 0, Qt::AlignTop);
  layout->addWidget(label, 1);
  dialog->setContentWidget(content);
  auto *cancel = new GlassButton(QStringLiteral("Cancel"), dialog);
  cancel->setObjectName(QStringLiteral("glassCancelButton"));
  auto *confirm = new GlassButton(confirmLabel, dialog);
  confirm->setObjectName(QStringLiteral("glassConfirmButton"));
  confirm->setDestructive(destructive);
  confirm->setEnabled(false);
  dialog->setActions({cancel, confirm});
  QObject::connect(toggle, &QAbstractButton::toggled, confirm, &QWidget::setEnabled);
  QObject::connect(cancel, &QAbstractButton::clicked, dialog, [dialog] {
    dialog->setProperty("glassAccepted", false);
    dialog->setOpen(false);
  });
  QObject::connect(confirm, &QAbstractButton::clicked, dialog, [dialog] {
    dialog->setProperty("glassAccepted", true);
    dialog->setOpen(false);
  });
  return detail::runGlassPrompt(dialog);
}

} // namespace lazycoder

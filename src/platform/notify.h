// Desktop notification (org.freedesktop.Notifications / Windows toast /
// macOS notification centre) plus a completion sound. Used by the in-app
// notification center when the app window is hidden, minimized or closed.
#pragma once

#include <QString>

namespace lazycoder::notify {

// Fire-and-forget OS notification. kind: info | success | warning | error | bot.
void send(const QString &title, const QString &body, const QString &kind = QStringLiteral("info"));

// Task completion: OS notification + the freedesktop "complete" sound when available.
void taskComplete(const QString &title, const QString &body);

} // namespace lazycoder::notify

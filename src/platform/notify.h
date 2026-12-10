// Desktop notification (org.freedesktop.Notifications) plus a completion
// sound, sent when a task finishes while the window is unfocused.
#pragma once

#include <QString>

namespace lazycoder::notify {

// Fire-and-forget: D-Bus Notify (5s timeout) and the freedesktop
// "complete" sound via paplay/pw-play when available.
void taskComplete(const QString &title, const QString &body);

} // namespace lazycoder::notify

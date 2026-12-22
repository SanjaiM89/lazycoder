#include "platform/notify.h"

#ifdef Q_OS_UNIX

#include <QDBusConnection>
#include <QDBusPendingCall>
#include <QDBusMessage>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace lazycoder::notify {
namespace {

void playCompleteSound()
{
  static const QStringList candidates{
      QStringLiteral("/usr/share/sounds/freedesktop/stereo/complete.oga"),
      QStringLiteral("/usr/share/sounds/freedesktop/stereo/dialog-information.oga"),
      QStringLiteral("/usr/share/sounds/freedesktop/stereo/message.oga"),
      QStringLiteral("/usr/share/sounds/freedesktop/stereo/bell.oga"),
  };
  QString sound;
  for (const QString &candidate : candidates) {
    if (QFileInfo::exists(candidate)) {
      sound = candidate;
      break;
    }
  }
  if (sound.isEmpty()) return;
  const QString paplay = QStandardPaths::findExecutable(QStringLiteral("paplay"));
  if (!paplay.isEmpty()) {
    QProcess::startDetached(paplay, {sound});
    return;
  }
  const QString pwPlay = QStandardPaths::findExecutable(QStringLiteral("pw-play"));
  if (!pwPlay.isEmpty()) QProcess::startDetached(pwPlay, {sound});
}

} // namespace

void taskComplete(const QString &title, const QString &body)
{
  QDBusConnection bus = QDBusConnection::sessionBus();
  if (bus.isConnected()) {
    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"),
        QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("Notify"));
    message << QStringLiteral("LazyCoder")
            << uint(0)
            << QStringLiteral("dialog-information")
            << title
            << body
            << QStringList()
            << QVariantMap()
            << 5000;
    bus.asyncCall(message);
  }
  playCompleteSound();
}

} // namespace lazycoder::notify
#else
namespace lazycoder::notify {
void taskComplete(const QString &, const QString &) {}
} // namespace lazycoder::notify
#endif

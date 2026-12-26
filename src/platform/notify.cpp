#include "platform/notify.h"

#include <QProcess>
#include <QStandardPaths>
#include <QStringList>

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
#include <QDBusConnection>
#include <QDBusPendingCall>
#include <QDBusMessage>
#include <QFileInfo>
#endif

namespace lazycoder::notify {

#if defined(Q_OS_WIN)

namespace {

QString powershellQuote(const QString &value)
{
  QString escaped = value;
  escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
  escaped.replace(QLatin1Char('\n'), QLatin1Char(' '));
  return QStringLiteral("'") + escaped + QStringLiteral("'");
}

} // namespace

void taskComplete(const QString &title, const QString &body)
{
  const QString powershell = QStandardPaths::findExecutable(QStringLiteral("powershell"));
  if (powershell.isEmpty()) return;
  const QString script = QStringLiteral(
      "[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, "
      "ContentType = WindowsRuntime] | Out-Null; "
      "$template = [Windows.UI.Notifications.ToastNotificationManager]::GetTemplateContent("
      "[Windows.UI.Notifications.ToastTemplateType]::ToastText02); "
      "$texts = $template.GetElementsByTagName('text'); "
      "$texts.Item(0).AppendChild($template.CreateTextNode(%1)) | Out-Null; "
      "$texts.Item(1).AppendChild($template.CreateTextNode(%2)) | Out-Null; "
      "$toast = [Windows.UI.Notifications.ToastNotification]::new($template); "
      "[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier('LazyCode')"
      ".Show($toast);")
      .arg(powershellQuote(title), powershellQuote(body));
  QProcess::startDetached(powershell,
                          {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                           QStringLiteral("-WindowStyle"), QStringLiteral("Hidden"),
                           QStringLiteral("-Command"), script});
}

#elif defined(Q_OS_MACOS)

void taskComplete(const QString &title, const QString &body)
{
  auto escape = [](QString value) {
    value.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    value.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    value.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return value;
  };
  const QString script = QStringLiteral("display notification \"%1\" with title \"%2\"")
                             .arg(escape(body), escape(title));
  const QString osascript = QStandardPaths::findExecutable(QStringLiteral("osascript"));
  if (!osascript.isEmpty())
    QProcess::startDetached(osascript, {QStringLiteral("-e"), script});
}

#elif defined(Q_OS_UNIX)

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
    message << QStringLiteral("LazyCode")
            << uint(0)
            << QStringLiteral("dialog-information")
            << title
            << body
            << QStringList()
            << QVariantMap()
            << 5000;
    bus.asyncCall(message);
  } else {
    const QString notifySend = QStandardPaths::findExecutable(QStringLiteral("notify-send"));
    if (!notifySend.isEmpty())
      QProcess::startDetached(notifySend, {title, body});
  }
  playCompleteSound();
}

#else

void taskComplete(const QString &, const QString &) {}

#endif

} // namespace lazycoder::notify

#include "ui/chatregistry.h"
#include "ui/chatview.h"

#include <QSet>

namespace lazycoder {

ChatRegistry::ChatRegistry(QObject *parent) : QObject(parent) {}

void ChatRegistry::registerView(const QString &sessionId, ChatView *view)
{
  if (sessionId.isEmpty() || !view) return;
  views_.insert(sessionId, view);
  emit viewRegistered(sessionId, view);
}

void ChatRegistry::registerSide(const QString &sideSessionId, ChatView *owner)
{
  if (sideSessionId.isEmpty() || !owner) return;
  sides_.insert(sideSessionId, owner);
}

void ChatRegistry::unregisterSession(const QString &sessionId)
{
  if (views_.remove(sessionId)) emit viewRemoved(sessionId);
}

void ChatRegistry::unregisterSide(const QString &sideSessionId)
{
  sides_.remove(sideSessionId);
}

void ChatRegistry::unregisterView(ChatView *view)
{
  if (!view) return;
  QStringList removed;
  for (auto it = views_.begin(); it != views_.end();) {
    if (it.value() == view) {
      removed.append(it.key());
      it = views_.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = sides_.begin(); it != sides_.end();) {
    if (it.value() == view) it = sides_.erase(it);
    else ++it;
  }
  for (const QString &id : removed) emit viewRemoved(id);
}

ChatView *ChatRegistry::viewFor(const QString &sessionId) const
{
  return views_.value(sessionId, nullptr);
}

ChatView *ChatRegistry::sideViewFor(const QString &sideSessionId) const
{
  return sides_.value(sideSessionId, nullptr);
}

QList<ChatView *> ChatRegistry::views() const
{
  QList<ChatView *> out;
  QSet<ChatView *> seen;
  for (auto it = views_.constBegin(); it != views_.constEnd(); ++it) {
    ChatView *view = it.value();
    if (view && !seen.contains(view)) {
      seen.insert(view);
      out.append(view);
    }
  }
  return out;
}

} // namespace lazycoder

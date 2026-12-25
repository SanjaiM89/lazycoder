#include "ui/chatregistry.h"
#include "ui/chatview.h"

#include <QSet>

namespace lazycoder {

ChatRegistry::ChatRegistry(QObject *parent) : QObject(parent) {}

void ChatRegistry::registerView(const QString &sessionId, ChatView *view)
{
  if (sessionId.isEmpty() || !view) return;
  views_.insert(sessionId, view);
  auto &list = allViews_[sessionId];
  bool found = false;
  for (const auto &entry : list) {
    if (entry == view) { found = true; break; }
  }
  if (!found) list.append(view);
  emit viewRegistered(sessionId, view);
}

void ChatRegistry::registerSide(const QString &sideSessionId, ChatView *owner)
{
  if (sideSessionId.isEmpty() || !owner) return;
  sides_.insert(sideSessionId, owner);
}

void ChatRegistry::unregisterSession(const QString &sessionId)
{
  allViews_.remove(sessionId);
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
  for (auto it = allViews_.begin(); it != allViews_.end();) {
    auto &list = it.value();
    list.erase(std::remove_if(list.begin(), list.end(),
                              [view](const QPointer<ChatView> &p) { return !p || p == view; }),
               list.end());
    if (list.isEmpty()) {
      removed.append(it.key());
      views_.remove(it.key());
      it = allViews_.erase(it);
    } else {
      if (views_.value(it.key()) == view)
        views_.insert(it.key(), list.last().data());
      ++it;
    }
  }
  for (auto it = views_.begin(); it != views_.end();) {
    if (it.value() == view) {
      if (!removed.contains(it.key())) removed.append(it.key());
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

QList<ChatView *> ChatRegistry::viewsFor(const QString &sessionId) const
{
  QList<ChatView *> out;
  const auto list = allViews_.value(sessionId);
  for (const auto &entry : list) {
    if (entry && !out.contains(entry.data())) out.append(entry.data());
  }
  if (out.isEmpty()) {
    if (ChatView *primary = views_.value(sessionId, nullptr)) out.append(primary);
  }
  return out;
}

ChatView *ChatRegistry::sideViewFor(const QString &sideSessionId) const
{
  return sides_.value(sideSessionId, nullptr);
}

QList<ChatView *> ChatRegistry::views() const
{
  QList<ChatView *> out;
  QSet<ChatView *> seen;
  for (auto it = allViews_.constBegin(); it != allViews_.constEnd(); ++it) {
    for (const auto &entry : it.value()) {
      ChatView *view = entry.data();
      if (view && !seen.contains(view)) {
        seen.insert(view);
        out.append(view);
      }
    }
  }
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

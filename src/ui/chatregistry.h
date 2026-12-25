// Maps every agent session id to the ChatView that presents it. A /btw side
// session maps to the same owner view as its parent task.
#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>

namespace lazycoder {

class ChatView;

class ChatRegistry : public QObject {
  Q_OBJECT
public:
  explicit ChatRegistry(QObject *parent = nullptr);

  void registerView(const QString &sessionId, ChatView *view);
  void registerSide(const QString &sideSessionId, ChatView *owner);
  void unregisterView(ChatView *view);
  void unregisterSession(const QString &sessionId);
  void unregisterSide(const QString &sideSessionId);

  ChatView *viewFor(const QString &sessionId) const;
  QList<ChatView *> viewsFor(const QString &sessionId) const;
  ChatView *sideViewFor(const QString &sideSessionId) const;
  QList<ChatView *> views() const;
  int count() const { return views_.size(); }

signals:
  void viewRegistered(const QString &sessionId, ChatView *view);
  void viewRemoved(const QString &sessionId);

private:
  QHash<QString, ChatView *> views_;
  QHash<QString, QList<QPointer<ChatView>>> allViews_;
  QHash<QString, ChatView *> sides_;
};

} // namespace lazycoder

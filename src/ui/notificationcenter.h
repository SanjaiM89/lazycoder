// Custom in-app notification component: stacked, themed, dismissible cards
// with kind icon, title, message, optional action and auto-dismiss progress.
// Used for every in-app notification while the app window is open; the
// platform OS notification is used instead when the window is hidden,
// minimized or the app is closed.
#pragma once

#include <QString>
#include <QVector>
#include <QWidget>

namespace lazycoder {

enum class NotificationKind { Info, Success, Warning, Error, Bot };

NotificationKind notificationKindFromString(const QString &kind);
QString notificationKindName(NotificationKind kind);

class NotificationCenter : public QWidget {
  Q_OBJECT
public:
  explicit NotificationCenter(QWidget *parent = nullptr);

  QString notify(const QString &title, const QString &message,
                 NotificationKind kind = NotificationKind::Info,
                 const QString &actionText = QString(), const QString &actionId = QString(),
                 int timeoutMs = 5200);
  QString notify(const QString &title, const QString &message, const QString &kind,
                 const QString &actionText = QString(), const QString &actionId = QString(),
                 int timeoutMs = 5200);
  void clearAll();
  void setAnchorMargin(int margin) { margin_ = margin; }
  int anchorMargin() const { return margin_; }
  int activeCount() const;
  void reposition();

signals:
  void actionTriggered(const QString &actionId);
  void clicked(const QString &id);
  void dismissed(const QString &id);

private:
  class Card;
  void removeCard(Card *card, bool emitDismissed, bool animate);

  QVector<Card *> cards_;
  int margin_ = 18;
  int nextId_ = 1;
};

} // namespace lazycoder

// Conversation storage compatible with the Electron app's conversations.json.
// Sessions keep their full schema - unknown fields are preserved on save - so
// an existing profile can be opened by either application during migration.
#pragma once

#include <QFuture>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QTimer>
#include <QVector>

namespace lazycoder {

struct ToolCall {
  QString id;
  QString name;
  QJsonObject input;
  QString output;
  QString status = QStringLiteral("running");
  qint64 startedAt = 0;
  qint64 finishedAt = 0;
  QJsonObject extra;

  QJsonObject toJson() const;
  static ToolCall fromJson(const QJsonObject &obj);
};

struct Message {
  QString id;
  QString role; // user | assistant | system
  QString content;
  QString reasoning;
  qint64 createdAt = 0;
  bool streaming = false;
  bool canContinue = false;
  QString error;
  QVector<ToolCall> toolCalls;
  // Ordered activity: [{type:text|reasoning|retry|tool, text|id|attempt...}],
  // the thread.js messageBlocks/tail order. Empty for legacy messages.
  QJsonArray parts;
  QJsonArray attachments;
  QJsonObject usage;
  QJsonObject extra;

  QJsonObject toJson() const;
  static Message fromJson(const QJsonObject &obj);
  bool isUser() const { return role == QStringLiteral("user"); }
  bool isAssistant() const { return role == QStringLiteral("assistant"); }
};

// Ordered-parts maintenance shared by the agent loop and the live thread
// mirror. Parts are {type:"text"|"reasoning",text}, {type:"tool",id} and
// {type:"retry",attempt,message[,delayMs]} in stream order.
void appendMessageTextPart(QJsonArray &parts, const QString &delta);
void appendMessageReasoningPart(QJsonArray &parts, const QString &delta);
void appendMessageToolPart(QJsonArray &parts, const QString &toolId);
void appendMessageRetryPart(QJsonArray &parts, int attempt, const QString &message, qint64 delayMs = 0);

// Streaming delta coalescer: appendMergedPart copies the whole accumulated
// segment per delta (O(n^2) bytes over a long stream, paid by every mirror
// of the stream). Owners buffer same-type deltas here (QString append is
// amortized) and flush() merges once — before any read of `parts`, any
// tool/retry part append, and at persist/finish. Type switches flush too,
// preserving part order.
struct PartDeltaBuffer {
  QString type; // pending run: "text" | "reasoning" (empty = nothing buffered)
  QString text;

  void append(QJsonArray &parts, const QString &partType, const QString &delta)
  {
    if (delta.isEmpty()) return;
    if (type == partType) {
      text += delta;
      return;
    }
    flush(parts);
    type = partType;
    text = delta;
  }

  void flush(QJsonArray &parts)
  {
    if (text.isEmpty()) {
      type.clear();
      return;
    }
    if (type == QStringLiteral("reasoning"))
      appendMessageReasoningPart(parts, text);
    else
      appendMessageTextPart(parts, text);
    type.clear();
    text.clear();
  }
};

struct Change {
  QString id;
  QString path;
  QString before;
  QString after;
  qint64 at = 0;
  bool reverted = false;
  QJsonObject extra;

  QJsonObject toJson() const;
  static Change fromJson(const QJsonObject &obj);
};

struct Goal {
  QString id;
  // Compare-and-set fence (DSH GoalRef.revision): incremented by the store
  // on every mutation so a stale model view can never update blindly.
  int revision = 1;
  QString objective;
  QString phase = QStringLiteral("active"); // active | paused | blocked | complete
  QString blockedCode;     // machine code while blocked (e.g. "round-limit"), else empty
  QString blockedReason;   // human explanation while blocked
  QString completionSummary;
  int maxRounds = 8;
  int roundsStarted = 0;
  qint64 createdAt = 0;
  qint64 updatedAt = 0;

  QJsonObject toJson() const;
  static Goal fromJson(const QJsonObject &obj);
  bool isActive() const { return phase == QStringLiteral("active"); }
};

struct Session {
  QString id;
  QString title = QStringLiteral("New task");
  QString workspace;
  QString mode = QStringLiteral("agent"); // agent | ask
  QString model;
  QString draft;
  bool pinned = false;
  bool archived = false;
  qint64 createdAt = 0;
  qint64 updatedAt = 0;
  QVector<Message> messages;
  QVector<Change> changes;
  QJsonArray attachments;
  Goal goal;
  bool hasGoal = false;
  QJsonObject extra;

  QJsonObject toJson() const;
  static Session fromJson(const QJsonObject &obj);
  QString displayWorkspace() const;
};

class ConversationStore {
public:
  explicit ConversationStore(QString directory);
  ~ConversationStore();

  void load();
  void save();
  // Coalesced save for hot paths (per-tool persistence): bursts of changes
  // serialize once after a short idle gap instead of rewriting the whole
  // store on the UI thread after every tool call. Flushed on destruction.
  void saveSoon();

  const QVector<Session> &sessions() const { return sessions_; }
  QVector<Session> &sessions() { return sessions_; }
  Session *find(const QString &id);
  const Session *find(const QString &id) const;
  int indexOf(const QString &id) const;

  Session &create(const QString &title, const QString &workspace, const QString &mode,
                  const QString &model = QString());
  void remove(const QString &id);
  // Ids evicted by the kMaxSessions cap in create() since the last drain.
  // The store itself cannot clean up per-session agent/UI state, so the
  // owner drains these and runs its revoke path for each.
  QStringList takeEvictedSessionIds()
  {
    QStringList out = evictedIds_;
    evictedIds_.clear();
    return out;
  }
  // Fork at the last completed assistant turn (DSH session fork): the new
  // session inherits the message prefix through that boundary, the goal/
  // todo snapshot, and changes up to the cut. Engine session ids and the
  // compaction archive are not carried over (fresh engine session;
  // /uncompact coherence only holds for the source log).
  Session *forkSession(const QString &sessionId);

  Message *append(const QString &sessionId, const Message &message);
  Message *findMessage(const QString &sessionId, const QString &messageId);
  void updateMessage(const QString &sessionId, const QString &messageId, const Message &message);

  Change addChange(const QString &sessionId, const QString &path, const QString &before,
                   const QString &after, const QJsonObject &extra = {});
  void revertChange(const QString &sessionId, const QString &changeId);
  // Conversation rewind (Kilo SessionRevert, scoped): revert every change
  // recorded at/after the last user message and drop all messages after
  // it (the user message itself is kept, ready to resend). Returns the
  // number of messages removed (0 = nothing to revert).
  int revertLastExchange(const QString &sessionId);

  Goal setGoal(const QString &sessionId, const QString &objective, int maxRounds);
  void updateGoal(const QString &sessionId, const Goal &goal);
  void clearGoal(const QString &sessionId);
  Session *resumeCandidate();

  // Sorted for the sidebar: pinned first, then most recently updated.
  QVector<Session *> ordered();
  QVector<Session *> orderedForWorkspace(const QString &workspace);

  QString directory() const { return directory_; }

  static QVector<Message> trimmed(const QVector<Message> &messages, int maxMessages = 1000);

private:
  // Serializes a snapshot copy off-thread. save() stays synchronous;
  // saveSoon() coalesces through saveTimer_ and flushes via flushAsync().
  void flushAsync();
  static void writeStoreFile(const QString &directory, const QVector<Session> &snapshot);

  QString directory_;
  QVector<Session> sessions_;
  QStringList evictedIds_;
  QTimer *saveTimer_ = nullptr;
  QFuture<void> saveFuture_;
  QFutureWatcher<void> saveWatcher_;
  bool savePending_ = false;  // coalesced mutation waiting for the timer
  bool saveInFlight_ = false; // worker is serializing a snapshot
  bool saveAgain_ = false;    // mutation arrived while a write was in flight
};

} // namespace lazycoder

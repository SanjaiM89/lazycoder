#pragma once
#include <QHash>
#include <QSet>
#include <QString>
namespace lazycoder {
inline bool detectWaitCycle(const QHash<QString,QString>& waits) {
    for (auto it = waits.begin(); it != waits.end(); ++it) {
        QSet<QString> seen;
        QString cur = it.key();
        while (waits.contains(cur)) {
            if (seen.contains(cur)) return true;
            seen.insert(cur);
            cur = waits.value(cur);
        }
    }
    return false;
}
enum class TaskStatus { Backlog, Ready, Working, Review, Done, Blocked, Failed };
inline bool canTransition(TaskStatus from, TaskStatus to) {
    if (from == to) return false;
    switch (from) {
        case TaskStatus::Backlog: return to == TaskStatus::Ready;
        case TaskStatus::Ready: return to == TaskStatus::Working;
        case TaskStatus::Working: return to == TaskStatus::Review;
        case TaskStatus::Review: return to == TaskStatus::Done || to == TaskStatus::Working;
        default: return to == TaskStatus::Blocked || to == TaskStatus::Failed || to == TaskStatus::Ready;
    }
}
class IAgentRunner {
public:
    virtual ~IAgentRunner() = default;
    virtual QString run(const QString& prompt) = 0;
};
class IMemoryBackend {
public:
    virtual ~IMemoryBackend() = default;
    virtual bool available() const { return true; }
};
class IEvaluator {
public:
    virtual ~IEvaluator() = default;
    virtual double evaluate() const { return 0.0; }
};
inline int rateLimitBackoffSeconds(int attempt) {
    static const int table[] = {5, 15, 60, 300};
    if (attempt < 0) attempt = 0;
    if (attempt >= 4) attempt = 3;
    return table[attempt];
}
inline constexpr bool PAPER_TRADING_ONLY = true;
inline constexpr int MAX_CONCURRENT_AGENTS = 2;

inline bool goalMentionsLiveTrading(const QString& text) {
    const QString t = text.toLower();
    return t.contains(QStringLiteral("live trading")) || t.contains(QStringLiteral("real order")) || t.contains(QStringLiteral("live order"));
}
} // namespace lazycoder

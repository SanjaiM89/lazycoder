#pragma once
#include <QCryptographicHash>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QVector>
#include <QSet>

namespace lazycoder {
namespace team {

struct Note {
    QString id, role, taskId;
    int iteration = 0;
    QString kind; // decision/result/gotcha/interface/blocker
    QString summary;
    QString evidence;
    QString next;
};

inline bool isValidHandoff(const Note& n) {
    if (n.kind != QStringLiteral("decision") && n.kind != QStringLiteral("result") && n.kind != QStringLiteral("gotcha") && n.kind != QStringLiteral("interface") && n.kind != QStringLiteral("blocker")) return false;
    if (n.summary.size() < 15 || n.summary.size() > 400) return false;
    // concrete: number, file, or reason
    bool concrete = false;
    for (QChar c : n.summary) if (c.isDigit()) { concrete = true; break; }
    if (!concrete && !n.summary.contains(QLatin1Char('.')) && !n.summary.contains(QLatin1Char('/')) && !n.summary.contains(QLatin1Char(':'))) concrete = false;
    else if (!concrete) concrete = n.summary.contains(QLatin1Char('.')) || n.summary.contains(QLatin1Char('/')) || n.summary.contains(QLatin1Char(':'));
    return concrete;
}

inline QString noteHash(const Note& n) {
    return QString::fromLatin1(QCryptographicHash::hash((n.kind + n.summary).toUtf8(), QCryptographicHash::Sha256).toHex());
}

// 3-gram overlap
inline double trigramOverlap(const QString& a, const QString& b) {
    auto grams = [](const QString& s) {
        QSet<QString> set;
        QString t = s.toLower();
        for (int i = 0; i + 3 <= t.size(); ++i) set.insert(t.mid(i, 3));
        return set;
    };
    QSet<QString> ga = grams(a), gb = grams(b);
    if (ga.isEmpty() || gb.isEmpty()) return 0.0;
    int inter = 0;
    for (const QString& g : ga) if (gb.contains(g)) ++inter;
    return double(inter) / double(qMax(ga.size(), gb.size()));
}

inline bool isDuplicateNote(const Note& n, const QVector<Note>& existing) {
    const QString h = noteHash(n);
    for (const Note& e : existing) {
        if (noteHash(e) == h) return true;
        if (trigramOverlap(n.summary, e.summary) >= 0.8) return true;
    }
    return false;
}

class IMemoryBackend {
public:
    virtual ~IMemoryBackend() = default;
    virtual bool available() const { return true; }
    virtual void addNote(const Note& note) = 0;
    virtual QVector<Note> allNotes() const = 0;
};

class LocalBackend : public IMemoryBackend {
    QString path_;
public:
    explicit LocalBackend(const QString& path) : path_(path) {}
    void addNote(const Note& note) override {
        QFile f(path_);
        if (!f.open(QIODevice::Append)) return;
        QJsonObject o;
        o[QStringLiteral("id")] = note.id;
        o[QStringLiteral("role")] = note.role;
        o[QStringLiteral("taskId")] = note.taskId;
        o[QStringLiteral("iteration")] = note.iteration;
        o[QStringLiteral("kind")] = note.kind;
        o[QStringLiteral("summary")] = note.summary;
        o[QStringLiteral("evidence")] = note.evidence;
        o[QStringLiteral("next")] = note.next;
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
        f.write("\n");
    }
    QVector<Note> allNotes() const override {
        QVector<Note> out;
        QFile f(path_);
        if (!f.open(QIODevice::ReadOnly)) return out;
        while (!f.atEnd()) {
            const QByteArray line = f.readLine().trimmed();
            if (line.isEmpty()) continue;
            const QJsonObject o = QJsonDocument::fromJson(line).object();
            Note n;
            n.id = o.value(QStringLiteral("id")).toString();
            n.role = o.value(QStringLiteral("role")).toString();
            n.taskId = o.value(QStringLiteral("taskId")).toString();
            n.iteration = o.value(QStringLiteral("iteration")).toInt();
            n.kind = o.value(QStringLiteral("kind")).toString();
            n.summary = o.value(QStringLiteral("summary")).toString();
            n.evidence = o.value(QStringLiteral("evidence")).toString();
            n.next = o.value(QStringLiteral("next")).toString();
            out.append(n);
        }
        return out;
    }
};

inline QString buildContextPack(const QVector<Note>& notes, int maxChars = 6000) {
    // pinned first: goal/best/failed by id prefix? We just include all, newest first, truncate.
    QString out;
    for (int i = notes.size() - 1; i >= 0; --i) {
        const Note& n = notes.at(i);
        QString line = QStringLiteral("[%1] %2: %3\n").arg(n.taskId, n.kind, n.summary);
        if (out.size() + line.size() > maxChars) break;
        out += line;
    }
    return out;
}

} // namespace team
} // namespace lazycoder

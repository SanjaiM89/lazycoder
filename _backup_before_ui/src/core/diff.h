// Line diff used by the change viewer: LCS-based unified output with context
// hunks. Large inputs fall back to a whole-file replacement listing so the UI
// can never hang on a quadratic table.
#pragma once

#include <QString>
#include <QPair>
#include <QVector>
#include <QStringList>

namespace lazycoder {

QStringList unifiedDiff(const QString &before, const QString &after, int contextLines = 3);

struct DiffRow {
  QChar type = QLatin1Char(' '); // ' ', '+', '-'
  int oldNo = 0;                 // 0 when absent
  int newNo = 0;
  QString text;
};

struct DiffRows {
  QVector<DiffRow> rows;
  int additions = 0;
  int deletions = 0;
  bool truncated = false;
};

// diff.js computeDiff: prefix/suffix-trimmed LCS rows (ctx rows included).
DiffRows computeDiffRows(const QString &before, const QString &after, int maxLines = 4000);

// diff.js diffStats: {additions, deletions} over at most 1200 lines a side.
QPair<int, int> diffStats(const QString &before, const QString &after);

} // namespace lazycoder

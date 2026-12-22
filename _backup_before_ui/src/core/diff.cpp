#include "core/diff.h"

#include <QVector>

namespace lazycoder {

QStringList unifiedDiff(const QString &before, const QString &after, int contextLines)
{
  const QStringList a = before.split(QLatin1Char('\n'));
  const QStringList b = after.split(QLatin1Char('\n'));
  const int n = int(a.size());
  const int m = int(b.size());
  const int context = qMax(0, contextLines);

  if (qint64(n) * qint64(m) > 4000000) {
    QStringList out;
    out << QStringLiteral("--- before") << QStringLiteral("+++ after");
    for (const QString &line : a) out << QLatin1Char('-') + line;
    for (const QString &line : b) out << QLatin1Char('+') + line;
    return out;
  }

  // LCS lengths from the end.
  QVector<QVector<int>> lcs(n + 1, QVector<int>(m + 1, 0));
  for (int i = n - 1; i >= 0; --i) {
    for (int j = m - 1; j >= 0; --j) {
      lcs[i][j] = a[i] == b[j] ? lcs[i + 1][j + 1] + 1
                              : qMax(lcs[i + 1][j], lcs[i][j + 1]);
    }
  }

  struct Op { QChar kind; QString line; };
  QVector<Op> ops;
  int i = 0;
  int j = 0;
  while (i < n && j < m) {
    if (a[i] == b[j]) {
      ops.append({QLatin1Char(' '), a[i]});
      ++i;
      ++j;
    } else if (lcs[i + 1][j] >= lcs[i][j + 1]) {
      ops.append({QLatin1Char('-'), a[i]});
      ++i;
    } else {
      ops.append({QLatin1Char('+'), b[j]});
      ++j;
    }
  }
  while (i < n) ops.append({QLatin1Char('-'), a[i++]});
  while (j < m) ops.append({QLatin1Char('+'), b[j++]});

  QVector<int> changed;
  for (int k = 0; k < ops.size(); ++k) {
    if (ops[k].kind != QLatin1Char(' ')) changed.append(k);
  }
  if (changed.isEmpty()) return {QStringLiteral("No changes")};

  QStringList out;
  out << QStringLiteral("--- before") << QStringLiteral("+++ after");

  int lineBefore = 1;
  int lineAfter = 1;
  QVector<int> lineBeforeAt(ops.size() + 1);
  QVector<int> lineAfterAt(ops.size() + 1);
  for (int k = 0; k < ops.size(); ++k) {
    lineBeforeAt[k] = lineBefore;
    lineAfterAt[k] = lineAfter;
    if (ops[k].kind != QLatin1Char('+')) ++lineBefore;
    if (ops[k].kind != QLatin1Char('-')) ++lineAfter;
  }
  lineBeforeAt[ops.size()] = lineBefore;
  lineAfterAt[ops.size()] = lineAfter;

  int index = 0;
  while (index < changed.size()) {
    int from = qMax(0, changed[index] - context);
    int to = qMin(int(ops.size()) - 1, changed[index] + context);
    int next = index + 1;
    while (next < changed.size() && changed[next] - context <= to + 1) {
      to = qMin(int(ops.size()) - 1, changed[next] + context);
      ++next;
    }
    out << QStringLiteral("@@ -%1 +%2 @@").arg(lineBeforeAt[from]).arg(lineAfterAt[from]);
    for (int k = from; k <= to; ++k) out << ops[k].kind + ops[k].line;
    index = next;
  }
  return out;
}


DiffRows computeDiffRows(const QString &before, const QString &after, int maxLines)
{
  DiffRows result;
  auto split = [](const QString &text) {
    if (text.isEmpty()) return QStringList{};
    return text.split(QLatin1Char('\n'));
  };
  QStringList oldLines = split(before).mid(0, maxLines);
  QStringList newLines = split(after).mid(0, maxLines);
  result.truncated = split(before).size() >= maxLines || split(after).size() >= maxLines;

  int start = 0;
  while (start < oldLines.size() && start < newLines.size() && oldLines[start] == newLines[start]) ++start;
  int oldEnd = oldLines.size();
  int newEnd = newLines.size();
  while (oldEnd > start && newEnd > start && oldLines[oldEnd - 1] == newLines[newEnd - 1]) {
    --oldEnd;
    --newEnd;
  }
  for (int i = 0; i < start; ++i) {
    result.rows.append({QLatin1Char(' '), i + 1, i + 1, oldLines[i]});
  }
  const QStringList a = oldLines.mid(start, oldEnd - start);
  const QStringList b = newLines.mid(start, newEnd - start);
  if (qint64(a.size()) * qint64(b.size()) > 1500000) {
    result.truncated = true;
    for (int i = 0; i < a.size(); ++i) {
      result.rows.append({QLatin1Char('-'), start + i + 1, 0, a[i]});
      ++result.deletions;
    }
    for (int j = 0; j < b.size(); ++j) {
      result.rows.append({QLatin1Char('+'), 0, start + j + 1, b[j]});
      ++result.additions;
    }
  } else {
    const int n = a.size();
    const int m = b.size();
    QVector<QVector<int>> table(n + 1, QVector<int>(m + 1, 0));
    for (int i = n - 1; i >= 0; --i) {
      for (int j = m - 1; j >= 0; --j) {
        table[i][j] = a[i] == b[j] ? table[i + 1][j + 1] + 1 : qMax(table[i + 1][j], table[i][j + 1]);
      }
    }
    int i = 0;
    int j = 0;
    while (i < n && j < m) {
      if (a[i] == b[j]) {
        result.rows.append({QLatin1Char(' '), start + i + 1, start + j + 1, a[i]});
        ++i;
        ++j;
      } else if (table[i + 1][j] >= table[i][j + 1]) {
        result.rows.append({QLatin1Char('-'), start + i + 1, 0, a[i]});
        ++result.deletions;
        ++i;
      } else {
        result.rows.append({QLatin1Char('+'), 0, start + j + 1, b[j]});
        ++result.additions;
        ++j;
      }
    }
    while (i < n) {
      result.rows.append({QLatin1Char('-'), start + i + 1, 0, a[i]});
      ++result.deletions;
      ++i;
    }
    while (j < m) {
      result.rows.append({QLatin1Char('+'), 0, start + j + 1, b[j]});
      ++result.additions;
      ++j;
    }
  }
  for (int tail = newEnd; tail < newLines.size(); ++tail) {
    result.rows.append({QLatin1Char(' '), oldEnd + (tail - newEnd) + 1, tail + 1, newLines[tail]});
  }
  return result;
}

QPair<int, int> diffStats(const QString &before, const QString &after)
{
  // diff.js computeDiff counting with maxLines = 1200: trim common affixes,
  // then LCS over the middle (whole-file fallback past 1.5M cells).
  QStringList a = before.split(QLatin1Char('\n'));
  QStringList b = after.split(QLatin1Char('\n'));
  if (before.isEmpty()) a.clear();
  if (after.isEmpty()) b.clear();
  a = a.mid(0, 1200);
  b = b.mid(0, 1200);

  int start = 0;
  while (start < a.size() && start < b.size() && a[start] == b[start]) ++start;
  int oldEnd = a.size();
  int newEnd = b.size();
  while (oldEnd > start && newEnd > start && a[oldEnd - 1] == b[newEnd - 1]) {
    --oldEnd;
    --newEnd;
  }
  const int oldCount = oldEnd - start;
  const int newCount = newEnd - start;
  if (qint64(oldCount) * qint64(newCount) > 1500000) {
    return {newCount, oldCount};
  }
  QVector<QVector<int>> lcs(oldCount + 1, QVector<int>(newCount + 1, 0));
  for (int i = oldCount - 1; i >= 0; --i) {
    for (int j = newCount - 1; j >= 0; --j) {
      lcs[i][j] = a[start + i] == b[start + j] ? lcs[i + 1][j + 1] + 1
                                               : qMax(lcs[i + 1][j], lcs[i][j + 1]);
    }
  }
  const int common = lcs[0][0];
  return {newCount - common, oldCount - common};
}

} // namespace lazycoder

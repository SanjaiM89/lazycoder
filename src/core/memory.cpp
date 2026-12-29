#include "core/memory.h"

#include <QByteArray>
#include <QFile>
#include <QtMath>

#ifdef Q_OS_LINUX
#include <unistd.h>
#endif

namespace lazycoder::memory {

namespace {

constexpr qint64 kMiB = 1024LL * 1024LL;
constexpr qint64 kGiB = 1024LL * kMiB;

#if defined(Q_OS_LINUX)
qint64 readProcessResidentBytes()
{
  QFile statm(QStringLiteral("/proc/self/statm"));
  if (!statm.open(QIODevice::ReadOnly)) return 0;
  const QList<QByteArray> fields = statm.read(256).simplified().split(' ');
  if (fields.size() < 2) return 0;
  bool ok = false;
  const qint64 residentPages = fields.at(1).toLongLong(&ok);
  if (!ok || residentPages < 0) return 0;
  const long pageSize = ::sysconf(_SC_PAGESIZE);
  return residentPages * qint64(pageSize > 0 ? pageSize : 4096);
}
#endif

} // namespace

Snapshot snapshot()
{
  Snapshot out;
#if defined(Q_OS_LINUX)
  QFile meminfo(QStringLiteral("/proc/meminfo"));
  if (meminfo.open(QIODevice::ReadOnly)) {
    qint64 memFree = 0;
    qint64 buffers = 0;
    qint64 cached = 0;
    bool haveAvailable = false;
    // /proc files report size 0, so QFile::atEnd() is immediately true;
    // read until readLine() hits EOF instead.
    while (true) {
      const QByteArray line = meminfo.readLine();
      if (line.isEmpty()) break;
      const qsizetype colon = line.indexOf(':');
      if (colon <= 0) continue;
      const QByteArray key = line.left(colon);
      const QByteArray value = line.mid(colon + 1).trimmed();
      bool ok = false;
      const qint64 kib = value.split(' ').value(0).toLongLong(&ok);
      if (!ok) continue;
      if (key == "MemTotal") out.totalBytes = kib * 1024;
      else if (key == "MemAvailable") {
        out.availableBytes = kib * 1024;
        haveAvailable = true;
      } else if (key == "MemFree") memFree = kib * 1024;
      else if (key == "Buffers") buffers = kib * 1024;
      else if (key == "Cached") cached = kib * 1024;
    }
    if (!haveAvailable) out.availableBytes = memFree + buffers + cached;
  }
  out.processBytes = readProcessResidentBytes();
#endif
  return out;
}

Pressure pressureFor(qint64 availableBytes, qint64 totalBytes)
{
  if (totalBytes <= 0) return Pressure::Normal;
  const qint64 available = qMax<qint64>(0, availableBytes);
  const qreal ratio = qreal(available) / qreal(totalBytes);
  if (available < 256 * kMiB || ratio < 0.06) return Pressure::Critical;
  if (available < kGiB || ratio < 0.15) return Pressure::Elevated;
  return Pressure::Normal;
}

Pressure pressure()
{
  const Snapshot snap = snapshot();
  if (!snap.valid()) return Pressure::Normal;
  return pressureFor(snap.availableBytes, snap.totalBytes);
}

bool canAdmit(qint64 bytes, Priority priority)
{
  if (bytes <= 0) return true;
  const Snapshot snap = snapshot();
  if (!snap.valid()) {
    const qint64 fallback = priority == Priority::Interactive ? 256 * kMiB
        : priority == Priority::Foreground                     ? 64 * kMiB
                                                               : 16 * kMiB;
    return bytes <= fallback;
  }
  const qint64 reserve = priority == Priority::Interactive
      ? qMin<qint64>(snap.totalBytes / 16, 256 * kMiB)
      : priority == Priority::Foreground ? qMin<qint64>(snap.totalBytes / 8, 512 * kMiB)
                                         : qMin<qint64>(snap.totalBytes / 4, kGiB);
  return snap.availableBytes > reserve && bytes <= snap.availableBytes - reserve;
}

qint64 cacheBudgetBytes()
{
  const Snapshot snap = snapshot();
  if (!snap.valid()) return 64 * kMiB;
  return qBound<qint64>(8 * kMiB, snap.availableBytes / 16, 256 * kMiB);
}

qint64 thumbnailCacheBudgetBytes()
{
  return qBound<qint64>(4 * kMiB, cacheBudgetBytes() / 4, 64 * kMiB);
}

qint64 maxEmbeddedImageBytes()
{
  const Pressure level = pressure();
  const qint64 base = level == Pressure::Normal ? 5 * kMiB
      : level == Pressure::Elevated            ? 1 * kMiB
                                               : 256 * 1024;
  const qint64 byAvailable = qMax<qint64>(256 * 1024, cacheBudgetBytes() / 2);
  return qMin(base, byAvailable);
}

int maxDecodePixels()
{
  switch (pressure()) {
  case Pressure::Normal: return 48 * 1000 * 1000;
  case Pressure::Elevated: return 16 * 1000 * 1000;
  case Pressure::Critical: return 8 * 1000 * 1000;
  }
  return 48 * 1000 * 1000;
}

int sessionCacheLimit()
{
  switch (pressure()) {
  case Pressure::Normal: return 6;
  case Pressure::Elevated: return 3;
  case Pressure::Critical: return 1;
  }
  return 6;
}

int iconCacheLimit()
{
  switch (pressure()) {
  case Pressure::Normal: return 768;
  case Pressure::Elevated: return 384;
  case Pressure::Critical: return 128;
  }
  return 768;
}

int maxPastedImageDimension()
{
  switch (pressure()) {
  case Pressure::Normal: return 4096;
  case Pressure::Elevated: return 2560;
  case Pressure::Critical: return 1600;
  }
  return 4096;
}

} // namespace lazycoder::memory

// Adaptive memory budgeting for caches, image decoding and background work.
// Interactive UI work gets first claim on memory; background caches and
// thumbnails shrink or defer as available memory drops.
#pragma once

#include <QtGlobal>

namespace lazycoder::memory {

enum class Pressure {
  Normal,
  Elevated,
  Critical,
};

enum class Priority {
  Interactive,
  Foreground,
  Background,
};

struct Snapshot {
  qint64 totalBytes = 0;
  qint64 availableBytes = 0;
  qint64 processBytes = 0;
  bool valid() const { return totalBytes > 0; }
};

// Current system memory snapshot (Linux: /proc/meminfo + process RSS; other
// platforms report what is available without platform-specific allocations).
Snapshot snapshot();

// Pure thresholds so callers/tests can reason about arbitrary memory sizes.
Pressure pressureFor(qint64 availableBytes, qint64 totalBytes);
Pressure pressure();
bool canAdmit(qint64 bytes, Priority priority);

// Budgets derived from the current pressure; callers should query these at
// cache/allocation time rather than caching the values.
qint64 cacheBudgetBytes();
qint64 thumbnailCacheBudgetBytes();
qint64 maxEmbeddedImageBytes();
int maxDecodePixels();
int sessionCacheLimit();
int iconCacheLimit();
int maxPastedImageDimension();

} // namespace lazycoder::memory

// Local hardware probing for the on-device TinyASR voice input.
#pragma once

#include <QString>
#include <QStringList>
#include <QtGlobal>

namespace lazycoder::audio {

enum class ComputeMode { Cpu, Gpu, Hybrid };

QString computeModeKey(ComputeMode mode);
ComputeMode computeModeFromKey(const QString &key);
QString computeModeLabel(ComputeMode mode);
QString computeModeDescription(ComputeMode mode, const struct HardwareInfo &hardware);

// TinyASR's upstream engine ships CPU SIMD kernels only. GPU/Hybrid remain
// selectable for users whose machines have a GPU, but the engine must report
// that it is falling back to CPU rather than pretending to use the device.
bool tinyAsrGpuSupported();

struct HardwareInfo {
  QString cpuName;
  int logicalCores = 0;
  int performanceCores = 0;
  QString simd;
  qint64 memoryBytes = 0;
  QStringList gpus;
  bool gpuDetected = false;
  QString gpuDetail;
  QStringList notes;

  QString cpuSummary() const;
  QString memorySummary() const;
  QString gpuSummary() const;
  QString summary() const;
};

HardwareInfo detectHardware();
int recommendedThreadCount(const HardwareInfo &hardware, ComputeMode mode);

} // namespace lazycoder::audio

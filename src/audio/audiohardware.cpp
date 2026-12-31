#include "audio/audiohardware.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThread>
#include <QVector>

namespace lazycoder::audio {

namespace {

QString readTextFile(const QString &path, qint64 limit = 256 * 1024)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  return QString::fromUtf8(file.read(limit));
}

QString cleanGpuName(QString name)
{
  name = name.trimmed();
  static const QRegularExpression revision(QStringLiteral("\\s*\\(rev [^)]*\\)\\s*$"));
  name.remove(revision);
  name = name.simplified();
  return name;
}

QStringList probeNvidiaSmi()
{
  QStringList gpus;
  const QString program = QStringLiteral("nvidia-smi");
  if (QStandardPaths::findExecutable(program).isEmpty()) return gpus;
  QProcess process;
  process.setProgram(program);
  process.setArguments({QStringLiteral("--query-gpu=name,memory.total"),
                        QStringLiteral("--format=csv,noheader")});
  process.start();
  if (!process.waitForStarted(800)) return gpus;
  if (!process.waitForFinished(1200)) {
    process.kill();
    process.waitForFinished(200);
    return gpus;
  }
  const QString out = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
  for (const QString &line : out.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QStringList parts = line.split(QLatin1Char(','));
    const QString name = cleanGpuName(parts.value(0));
    if (name.isEmpty()) continue;
    const QString memory = parts.value(1).trimmed();
    gpus.append(memory.isEmpty() ? name : QStringLiteral("%1 (%2)").arg(name, memory));
  }
  return gpus;
}

QStringList probeLspci()
{
  QStringList gpus;
  const QString program = QStringLiteral("lspci");
  if (QStandardPaths::findExecutable(program).isEmpty()) return gpus;
  QProcess process;
  process.setProgram(program);
  process.start();
  if (!process.waitForStarted(800)) return gpus;
  if (!process.waitForFinished(1200)) {
    process.kill();
    process.waitForFinished(200);
    return gpus;
  }
  const QString out = QString::fromUtf8(process.readAllStandardOutput());
  for (const QString &line : out.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    if (!line.contains(QStringLiteral("VGA compatible controller"))
        && !line.contains(QStringLiteral("3D controller"))
        && !line.contains(QStringLiteral("Display controller")))
      continue;
    const int colon = line.indexOf(QStringLiteral(": "));
    if (colon < 0) continue;
    const QString name = cleanGpuName(line.mid(colon + 2));
    if (!name.isEmpty()) gpus.append(name);
  }
  return gpus;
}

QStringList probeSysfsGpus()
{
  QStringList gpus;
  const QDir drm(QStringLiteral("/sys/class/drm"));
  const QStringList entries = drm.entryList(QStringList{QStringLiteral("card*")}, QDir::Dirs | QDir::NoDotAndDotDot);
  static const QRegularExpression cardPattern(QStringLiteral("^card\\d+$"));
  for (const QString &entry : entries) {
    if (!cardPattern.match(entry).hasMatch()) continue;
    const QString uevent = readTextFile(drm.filePath(entry + QStringLiteral("/device/uevent")), 4096);
    if (uevent.isEmpty()) continue;
    QString driver;
    QString pciId;
    for (const QString &line : uevent.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
      if (line.startsWith(QStringLiteral("DRIVER="))) driver = line.mid(7).trimmed();
      else if (line.startsWith(QStringLiteral("PCI_ID="))) pciId = line.mid(7).trimmed();
    }
    const QString vendor = pciId.section(QLatin1Char(':'), 0, 0).toUpper();
    QString name;
    if (vendor == QStringLiteral("10DE")) name = QStringLiteral("NVIDIA GPU");
    else if (vendor == QStringLiteral("1002")) name = QStringLiteral("AMD Radeon GPU");
    else if (vendor == QStringLiteral("8086")) name = QStringLiteral("Intel Graphics");
    else if (!driver.isEmpty()) name = driver;
    if (name.isEmpty()) continue;
    if (!driver.isEmpty()) name += QStringLiteral(" (%1)").arg(driver);
    if (pciId.isEmpty()) gpus.append(name);
    else gpus.append(QStringLiteral("%1 %2").arg(name, pciId));
  }
  return gpus;
}

QString gpuVendorKey(const QString &name)
{
  const QString lower = name.toLower();
  if (lower.contains(QStringLiteral("nvidia"))) return QStringLiteral("nvidia");
  if (lower.contains(QStringLiteral("amd")) || lower.contains(QStringLiteral("radeon"))) return QStringLiteral("amd");
  if (lower.contains(QStringLiteral("intel"))) return QStringLiteral("intel");
  return QString();
}

QStringList probeGpus(QString *detail)
{
  QStringList gpus;
  QStringList vendors;
  const auto add = [&](const QString &gpu) {
    const QString key = gpuVendorKey(gpu);
    if (!key.isEmpty() && vendors.contains(key)) return;
    if (!key.isEmpty()) vendors.append(key);
    gpus.append(gpu);
  };
  for (const QString &gpu : probeNvidiaSmi()) add(gpu);
  for (const QString &gpu : probeLspci()) add(gpu);
  if (gpus.isEmpty()) {
    for (const QString &gpu : probeSysfsGpus()) add(gpu);
  }
#ifdef Q_OS_WIN
  if (gpus.isEmpty()) {
    QProcess process;
    process.start(QStringLiteral("powershell"),
                  {QStringLiteral("-NoProfile"), QStringLiteral("-Command"),
                   QStringLiteral("Get-CimInstance Win32_VideoController | Select-Object -ExpandProperty Name")});
    if (process.waitForStarted(800) && process.waitForFinished(1500)) {
      for (const QString &line : QString::fromUtf8(process.readAllStandardOutput())
                                     .split(QLatin1Char('\n'), Qt::SkipEmptyParts))
        add(cleanGpuName(line));
    } else {
      process.kill();
      process.waitForFinished(200);
    }
  }
#endif
#ifdef Q_OS_MACOS
  if (gpus.isEmpty()) {
    QProcess process;
    process.start(QStringLiteral("system_profiler"), {QStringLiteral("SPDisplaysDataType")});
    if (process.waitForStarted(800) && process.waitForFinished(1500)) {
      for (const QString &line : QString::fromUtf8(process.readAllStandardOutput())
                                     .split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QStringLiteral("Chipset Model:"))) {
          add(cleanGpuName(trimmed.mid(14)));
        }
      }
    } else {
      process.kill();
      process.waitForFinished(200);
    }
  }
#endif
  if (detail) *detail = gpus.join(QStringLiteral(" · "));
  return gpus;
}

QString formatBytes(qint64 bytes)
{
  if (bytes <= 0) return QString();
  const double gib = double(bytes) / (1024.0 * 1024.0 * 1024.0);
  if (gib >= 1.0) return QStringLiteral("%1 GiB").arg(gib, 0, 'f', 1);
  const double mib = double(bytes) / (1024.0 * 1024.0);
  return QStringLiteral("%1 MiB").arg(mib, 0, 'f', 0);
}

} // namespace

bool tinyAsrGpuSupported() { return false; }

QString computeModeKey(ComputeMode mode)
{
  switch (mode) {
  case ComputeMode::Cpu: return QStringLiteral("cpu");
  case ComputeMode::Gpu: return QStringLiteral("gpu");
  case ComputeMode::Hybrid: return QStringLiteral("hybrid");
  }
  return QStringLiteral("cpu");
}

ComputeMode computeModeFromKey(const QString &key)
{
  const QString lower = key.trimmed().toLower();
  if (lower == QStringLiteral("gpu")) return ComputeMode::Gpu;
  if (lower == QStringLiteral("hybrid")) return ComputeMode::Hybrid;
  return ComputeMode::Cpu;
}

QString computeModeLabel(ComputeMode mode)
{
  switch (mode) {
  case ComputeMode::Cpu: return QStringLiteral("CPU");
  case ComputeMode::Gpu: return QStringLiteral("GPU");
  case ComputeMode::Hybrid: return QStringLiteral("Hybrid");
  }
  return QStringLiteral("CPU");
}

QString computeModeDescription(ComputeMode mode, const HardwareInfo &hardware)
{
  const int threads = recommendedThreadCount(hardware, mode);
  switch (mode) {
  case ComputeMode::Cpu:
    return QStringLiteral("CPU SIMD (%1) · %2 thread%3")
        .arg(hardware.simd.isEmpty() ? QStringLiteral("portable") : hardware.simd)
        .arg(threads)
        .arg(threads == 1 ? QString() : QStringLiteral("s"));
  case ComputeMode::Gpu:
    if (hardware.gpus.isEmpty()) return QStringLiteral("No GPU detected on this machine");
    if (!tinyAsrGpuSupported())
      return QStringLiteral("GPU detected — TinyASR upstream has no GPU backend, so CPU SIMD is used");
    return QStringLiteral("GPU offload");
  case ComputeMode::Hybrid:
    if (!tinyAsrGpuSupported())
      return QStringLiteral("CPU SIMD across %1 cores — GPU acceleration is not available in TinyASR yet").arg(threads);
    return QStringLiteral("CPU + GPU split across %1 workers").arg(threads);
  }
  return QString();
}

QString HardwareInfo::cpuSummary() const
{
  QStringList parts;
  if (!cpuName.isEmpty()) parts.append(cpuName);
  if (logicalCores > 0) parts.append(QStringLiteral("%1 cores").arg(logicalCores));
  if (!simd.isEmpty()) parts.append(simd);
  return parts.join(QStringLiteral(" · "));
}

QString HardwareInfo::memorySummary() const
{
  const QString memory = formatBytes(memoryBytes);
  return memory.isEmpty() ? QString() : QStringLiteral("%1 RAM").arg(memory);
}

QString HardwareInfo::gpuSummary() const
{
  if (gpus.isEmpty()) return QStringLiteral("No discrete GPU detected");
  return gpus.join(QStringLiteral(" · "));
}

QString HardwareInfo::summary() const
{
  QStringList parts;
  const QString cpu = cpuSummary();
  if (!cpu.isEmpty()) parts.append(cpu);
  const QString mem = memorySummary();
  if (!mem.isEmpty()) parts.append(mem);
  const QString gpu = gpuSummary();
  if (!gpu.isEmpty()) parts.append(gpu);
  return parts.join(QStringLiteral(" · "));
}

HardwareInfo detectHardware()
{
  HardwareInfo info;
#ifdef Q_OS_LINUX
  const QString cpuinfo = readTextFile(QStringLiteral("/proc/cpuinfo"), 1024 * 1024);
  int processors = 0;
  QStringList flags;
  for (const QString &line : cpuinfo.split(QLatin1Char('\n'))) {
    if (line.startsWith(QStringLiteral("processor"))) {
      ++processors;
    } else if (line.startsWith(QStringLiteral("model name")) && info.cpuName.isEmpty()) {
      const int colon = line.indexOf(QLatin1Char(':'));
      if (colon >= 0) info.cpuName = line.mid(colon + 1).trimmed();
    } else if (line.startsWith(QStringLiteral("flags")) || line.startsWith(QStringLiteral("Features"))) {
      const int colon = line.indexOf(QLatin1Char(':'));
      if (colon >= 0) flags = line.mid(colon + 1).trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    }
  }
  info.logicalCores = processors > 0 ? processors : QThread::idealThreadCount();
  if (info.cpuName.isEmpty()) info.cpuName = QSysInfo::prettyProductName();
  if (flags.contains(QStringLiteral("avx512vnni"))) info.simd = QStringLiteral("AVX-512 VNNI");
  else if (flags.contains(QStringLiteral("avx512f"))) info.simd = QStringLiteral("AVX-512");
  else if (flags.contains(QStringLiteral("avx2"))) info.simd = QStringLiteral("AVX2");
  else if (flags.contains(QStringLiteral("avx"))) info.simd = QStringLiteral("AVX");
  else if (flags.contains(QStringLiteral("sse4_2"))) info.simd = QStringLiteral("SSE4.2");
  else if (flags.contains(QStringLiteral("asimd")) || flags.contains(QStringLiteral("neon"))) info.simd = QStringLiteral("NEON");
  else info.simd = QStringLiteral("scalar");

  // Performance cluster: cpu_capacity exists on hybrid Intel/ARM machines.
  int maxCapacity = 0;
  QVector<int> capacities;
  const QDir cpuDir(QStringLiteral("/sys/devices/system/cpu"));
  const QStringList cpus = cpuDir.entryList(QStringList{QStringLiteral("cpu[0-9]*")}, QDir::Dirs | QDir::NoDotAndDotDot);
  for (const QString &cpu : cpus) {
    bool ok = false;
    const int cap = readTextFile(cpuDir.filePath(cpu + QStringLiteral("/cpu_capacity")), 64).trimmed().toInt(&ok);
    if (ok && cap > 0) {
      capacities.append(cap);
      maxCapacity = qMax(maxCapacity, cap);
    }
  }
  if (!capacities.isEmpty() && maxCapacity > 0) {
    int fast = 0;
    for (int cap : capacities) {
      if (cap * 10 >= maxCapacity * 9) ++fast;
    }
    info.performanceCores = qMax(1, fast);
  } else {
    info.performanceCores = info.logicalCores;
  }

  const QString meminfo = readTextFile(QStringLiteral("/proc/meminfo"), 16 * 1024);
  for (const QString &line : meminfo.split(QLatin1Char('\n'))) {
    if (!line.startsWith(QStringLiteral("MemTotal:"))) continue;
    const QStringList parts = line.section(QLatin1Char(':'), 1).simplified().split(QLatin1Char(' '));
    bool ok = false;
    const qint64 kib = parts.value(0).toLongLong(&ok);
    if (ok) info.memoryBytes = kib * 1024;
    break;
  }
#else
  info.cpuName = QSysInfo::prettyProductName();
  info.logicalCores = QThread::idealThreadCount();
  info.performanceCores = info.logicalCores;
  info.simd = QStringLiteral("portable");
#endif
  if (info.logicalCores <= 0) info.logicalCores = 1;
  if (info.performanceCores <= 0) info.performanceCores = info.logicalCores;

  info.gpus = probeGpus(&info.gpuDetail);
  info.gpuDetected = !info.gpus.isEmpty();
  if (!info.gpuDetected) info.notes.append(QStringLiteral("No GPU detected; CPU SIMD will be used."));
  else if (!tinyAsrGpuSupported())
    info.notes.append(QStringLiteral("TinyASR upstream is CPU-SIMD only; GPU/Hybrid choices use CPU fallback."));
  return info;
}

int recommendedThreadCount(const HardwareInfo &hardware, ComputeMode mode)
{
  const int logical = qMax(1, hardware.logicalCores);
  const int fast = qMax(1, hardware.performanceCores > 0 ? hardware.performanceCores : logical);
  switch (mode) {
  case ComputeMode::Cpu:
  case ComputeMode::Gpu:
    return qBound(1, fast, 4);
  case ComputeMode::Hybrid:
    return qBound(1, logical, 8);
  }
  return qBound(1, fast, 4);
}

} // namespace lazycoder::audio

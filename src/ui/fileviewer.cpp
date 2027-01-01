#include "ui/fileviewer.h"

#include "core/paths.h"
#include "ui/fileparsers.h"
#include "ui/filepreview.h"
#include "ui/icons.h"
#include "ui/markdown.h"
#include "ui/widgets.h"

#include <QApplication>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSharedPointer>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTextBrowser>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

#ifdef LAZYCODER_WEBENGINE
#include <QWebEngineSettings>
#include <QWebEngineView>
#endif
#ifdef LAZYCODER_PDF
#include <QPdfDocument>
#include <QPdfPageNavigator>
#include <QPdfView>
#endif
#ifdef LAZYCODER_MULTIMEDIA
#include <QAudioOutput>
#include <QMediaPlayer>
#include <QSlider>
#include <QVideoWidget>
#endif

namespace lazycoder {

namespace {

constexpr qint64 kMaxTextPreviewBytes = 4 * 1024 * 1024;

struct RawFile {
  QByteArray bytes;
  bool truncated = false;
  bool ok = false;
};

RawFile readBoundedFile(const QString &path, qint64 maxBytes)
{
  RawFile out;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return out;
  out.ok = true;
  if (file.size() > maxBytes) {
    out.bytes = file.read(maxBytes);
    out.truncated = true;
  } else {
    out.bytes = file.readAll();
  }
  return out;
}

bool isVideoSuffix(const QString &suffix)
{
  static const QStringList list{
      QStringLiteral("mp4"), QStringLiteral("mov"), QStringLiteral("mkv"), QStringLiteral("webm"),
      QStringLiteral("avi"), QStringLiteral("m4v"), QStringLiteral("mpg"), QStringLiteral("mpeg"),
      QStringLiteral("wmv"), QStringLiteral("3gp"), QStringLiteral("flv")};
  return list.contains(suffix);
}

QString findLibreOffice()
{
  const QStringList names{
      QStringLiteral("soffice"), QStringLiteral("libreoffice")};
  for (const QString &name : names) {
    const QString found = QStandardPaths::findExecutable(name);
    if (!found.isEmpty()) return found;
  }
  QStringList candidates;
#if defined(Q_OS_WIN)
  candidates << QStringLiteral("C:/Program Files/LibreOffice/program/soffice.exe")
             << QStringLiteral("C:/Program Files (x86)/LibreOffice/program/soffice.exe");
#elif defined(Q_OS_MACOS)
  candidates << QStringLiteral("/Applications/LibreOffice.app/Contents/MacOS/soffice");
#else
  candidates << QStringLiteral("/usr/lib/libreoffice/program/soffice")
             << QStringLiteral("/usr/bin/libreoffice")
             << QStringLiteral("/snap/bin/libreoffice");
#endif
  for (const QString &candidate : candidates) {
    if (QFileInfo::exists(candidate)) return candidate;
  }
  return {};
}

// Converts an Office file to PDF with a throwaway LibreOffice profile and a
// hard timeout. Never executes macros: --convert-to is a headless import/export
// only and the profile is fresh. Runs on a worker thread.
QString libreOfficeToPdf(const QString &source, const QString &cacheDir, QString *error)
{
  const QString soffice = findLibreOffice();
  if (soffice.isEmpty()) return {};
  QDir().mkpath(cacheDir);
  QFileInfo src(source);
  const QString stamp = QStringLiteral("%1|%2|%3")
                            .arg(src.absoluteFilePath())
                            .arg(src.size())
                            .arg(src.lastModified().toMSecsSinceEpoch());
  const QString key = QString::fromLatin1(
      QCryptographicHash::hash(stamp.toUtf8(), QCryptographicHash::Sha1).toHex());
  const QString cached = QDir(cacheDir).filePath(key + QStringLiteral(".pdf"));
  if (QFileInfo::exists(cached) && QFileInfo(cached).size() > 100) return cached;

  const QString workDir = QDir(cacheDir).filePath(key + QStringLiteral("-work"));
  QDir(workDir).removeRecursively();
  QDir().mkpath(workDir);
  const QString profileDir = QDir(workDir).filePath(QStringLiteral("profile"));
  QDir().mkpath(profileDir);
  const QString outDir = QDir(workDir).filePath(QStringLiteral("out"));
  QDir().mkpath(outDir);

  QProcess process;
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("HOME"), profileDir);
  process.setProcessEnvironment(env);
  process.setWorkingDirectory(workDir);
  process.setProgram(soffice);
  process.setArguments({
      QStringLiteral("--headless"), QStringLiteral("--nologo"), QStringLiteral("--norestore"),
      QStringLiteral("--nolockcheck"), QStringLiteral("--nodefault"),
      QStringLiteral("-env:UserInstallation=") + QUrl::fromLocalFile(profileDir).toString(),
      QStringLiteral("--convert-to"), QStringLiteral("pdf"),
      QStringLiteral("--outdir"), outDir, src.absoluteFilePath()});
  process.start();
  if (!process.waitForStarted(5000)) {
    if (error) *error = QStringLiteral("LibreOffice could not be started.");
    return {};
  }
  if (!process.waitForFinished(20000)) {
    process.kill();
    process.waitForFinished(1500);
    QDir(workDir).removeRecursively();
    if (error) *error = QStringLiteral("LibreOffice conversion timed out.");
    return {};
  }
  const QString produced = QDir(outDir).filePath(src.completeBaseName() + QStringLiteral(".pdf"));
  if (!QFileInfo::exists(produced) || QFileInfo(produced).size() <= 100) {
    QDir(workDir).removeRecursively();
    if (error) *error = QStringLiteral("LibreOffice could not convert this file.");
    return {};
  }
  QFile::remove(cached);
  if (!QFile::rename(produced, cached)) {
    QFile::copy(produced, cached);
  }
  QDir(workDir).removeRecursively();
  return QFileInfo::exists(cached) ? cached : QString();
}

QWidget *infoCard(const QString &path, const QString &iconName, const QString &title,
                  const QString &description, QWidget *parent)
{
  auto *card = new QWidget(parent);
  card->setObjectName(QStringLiteral("fileInfoCard"));
  auto *layout = new QVBoxLayout(card);
  layout->setContentsMargins(24, 24, 24, 24);
  layout->setSpacing(10);
  layout->addStretch(1);
  layout->addWidget(new IconChip(iconName, ChipTone::Primary, 48, card), 0, Qt::AlignHCenter);
  auto *titleLabel = new QLabel(title, card);
  titleLabel->setFont(uiFont(13, QFont::DemiBold));
  titleLabel->setAlignment(Qt::AlignCenter);
  titleLabel->setWordWrap(true);
  layout->addWidget(titleLabel);
  auto *descLabel = new QLabel(description, card);
  descLabel->setFont(uiFont(11));
  descLabel->setAlignment(Qt::AlignCenter);
  descLabel->setWordWrap(true);
  descLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  {
    QPalette pal = descLabel->palette();
    pal.setColor(QPalette::WindowText, theme().textMuted);
    descLabel->setPalette(pal);
  }
  layout->addWidget(descLabel);
  auto *open = new QPushButton(QStringLiteral("Open externally"), card);
  open->setCursor(Qt::PointingHandCursor);
  open->setFont(uiFont(12));
  QObject::connect(open, &QPushButton::clicked, card,
                   [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); });
  layout->addWidget(open, 0, Qt::AlignHCenter);
  layout->addStretch(1);
  return card;
}

QString jsonScalarText(const QJsonValue &value)
{
  switch (value.type()) {
  case QJsonValue::Null: return QStringLiteral("null");
  case QJsonValue::Bool: return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  case QJsonValue::Double: {
    const double d = value.toDouble();
    if (std::floor(d) == d && qAbs(d) < 1e15) return QString::number(qint64(d));
    return QString::number(d, 'g', 15);
  }
  case QJsonValue::String: return QStringLiteral("\"%1\"").arg(value.toString());
  default: return {};
  }
}

void fillJsonTree(QTreeWidgetItem *parentItem, const QJsonValue &value, int depth, int *items,
                  int maxItems)
{
  if (depth > 64 || *items >= maxItems) return;
  if (value.isObject()) {
    const QJsonObject obj = value.toObject();
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
      if (*items >= maxItems) return;
      auto *child = new QTreeWidgetItem(parentItem);
      child->setText(0, it.key());
      if (it.value().isObject()) {
        child->setText(1, QStringLiteral("{ %1 }").arg(it.value().toObject().size()));
        ++*items;
        fillJsonTree(child, it.value(), depth + 1, items, maxItems);
      } else if (it.value().isArray()) {
        child->setText(1, QStringLiteral("[ %1 ]").arg(it.value().toArray().size()));
        ++*items;
        fillJsonTree(child, it.value(), depth + 1, items, maxItems);
      } else {
        child->setText(1, jsonScalarText(it.value()));
        ++*items;
      }
    }
  } else if (value.isArray()) {
    const QJsonArray arr = value.toArray();
    for (int i = 0; i < arr.size(); ++i) {
      if (*items >= maxItems) return;
      auto *child = new QTreeWidgetItem(parentItem);
      child->setText(0, QStringLiteral("[%1]").arg(i));
      if (arr.at(i).isObject()) {
        child->setText(1, QStringLiteral("{ %1 }").arg(arr.at(i).toObject().size()));
        ++*items;
        fillJsonTree(child, arr.at(i), depth + 1, items, maxItems);
      } else if (arr.at(i).isArray()) {
        child->setText(1, QStringLiteral("[ %1 ]").arg(arr.at(i).toArray().size()));
        ++*items;
        fillJsonTree(child, arr.at(i), depth + 1, items, maxItems);
      } else {
        child->setText(1, jsonScalarText(arr.at(i)));
        ++*items;
      }
    }
  }
}

} // namespace

// --------------------------------------------------------------- Load data

struct FileViewer::Loaded {
  FileKind kind = FileKind::Binary;
  QString error;
  qint64 size = 0;
  qint64 mtime = 0;
  QImage image;
  bool animated = false;
  WordDocument word;
  PresentationData presentation;
  SpreadsheetData sheet;
  QJsonDocument json;
  QString jsonError;
  QByteArray raw;
  bool truncated = false;
  QVector<ZipEntryInfo> zip;
  bool zipTruncated = false;
  QString pdfPath;   // exact LibreOffice conversion result
  QString hint;      // install hint / approximation note
};

class FileViewer::LoadWatcher : public QFutureWatcher<Loaded> {};

namespace {

FileViewer::Loaded loadFileData(const QString &path, FileKind kind)
{
  FileViewer::Loaded out;
  out.kind = kind;
  const QFileInfo info(path);
  out.size = info.size();
  out.mtime = info.lastModified().toMSecsSinceEpoch();
  if (!info.exists() || !info.isFile()) {
    out.error = QStringLiteral("The file no longer exists.");
    return out;
  }
  switch (kind) {
  case FileKind::Image: {
    QImageReader reader(path);
    reader.setAutoTransform(true);
    out.animated = reader.supportsAnimation();
    const QSize size = reader.size();
    if (size.isValid() && size.width() > 0 && size.height() > 0) {
      if (qint64(size.width()) * size.height() > 48LL * 1000 * 1000) {
        out.error = QStringLiteral("This image is too large to display safely.");
        return out;
      }
      if (qMax(size.width(), size.height()) > 4096)
        reader.setScaledSize(size.scaled(4096, 4096, Qt::KeepAspectRatio));
    }
    out.image = reader.read();
    if (out.image.isNull() && !out.animated)
      out.error = QStringLiteral("Could not display this image.");
    break;
  }
  case FileKind::Pdf:
  case FileKind::Media:
    break;
  case FileKind::Csv:
    out.sheet = parseCsvFile(path, info.suffix().toLower() == QStringLiteral("tsv"));
    break;
  case FileKind::Spreadsheet:
    out.sheet = parseXlsx(path);
    break;
  case FileKind::Document: {
    const QString suffix = info.suffix().toLower();
    // Try the exact LibreOffice view first for Word/PowerPoint.
    if (suffix == QStringLiteral("docx") || suffix == QStringLiteral("pptx")) {
      QString loError;
      const QString cacheDir =
          QDir(FileViewer::cacheDirectory()).filePath(QStringLiteral("office"));
      out.pdfPath = libreOfficeToPdf(path, cacheDir, &loError);
      if (out.pdfPath.isEmpty()) {
        out.hint = loError.isEmpty()
            ? QStringLiteral("Showing an approximate built-in view. Install LibreOffice for an "
                             "exact layout.")
            : QStringLiteral("Showing an approximate built-in view (%1).").arg(loError);
      }
    }
    if (suffix == QStringLiteral("docx")) {
      out.word = parseDocx(path);
      if (out.word.html.isEmpty() && out.pdfPath.isEmpty())
        out.error = out.word.error;
    } else if (suffix == QStringLiteral("pptx")) {
      out.presentation = parsePptx(path);
      if (out.presentation.slides.isEmpty() && out.pdfPath.isEmpty())
        out.error = out.presentation.error;
    } else {
      out.error = QStringLiteral("This Office format can't be previewed here.");
    }
    break;
  }
  case FileKind::Html:
  case FileKind::Markdown: {
    RawFile raw = readBoundedFile(path, kMaxTextPreviewBytes);
    if (!raw.ok) out.error = QStringLiteral("Could not open the file.");
    out.raw = raw.bytes;
    out.truncated = raw.truncated;
    break;
  }
  case FileKind::Json: {
    out.json = parseJsonBounded(path, 16LL * 1024 * 1024, &out.jsonError);
    if (!out.jsonError.isEmpty() || out.json.isNull()) {
      RawFile raw = readBoundedFile(path, 256 * 1024);
      out.raw = raw.bytes;
      if (out.jsonError.isEmpty()) out.jsonError = QStringLiteral("The JSON file is empty.");
    }
    break;
  }
  case FileKind::Zip: {
    out.zip = listZip(path, 5000, &out.zipTruncated);
    if (out.zip.isEmpty() && out.size > 0)
      out.error = QStringLiteral("This is not a readable ZIP archive.");
    break;
  }
  case FileKind::Binary:
  case FileKind::Text:
    break;
  }
  return out;
}

} // namespace

// ------------------------------------------------------------------- Frame

QString FileViewer::cacheDirectory()
{
  return QDir(paths::userDataDir()).filePath(QStringLiteral("cache/file-viewer"));
}

FileViewer::FileViewer(const QString &path, QWidget *parent) : QWidget(parent), path_(path)
{
  setObjectName(QStringLiteral("fileViewer"));
  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);

  header_ = new QWidget(this);
  header_->setObjectName(QStringLiteral("fileViewerHeader"));
  auto *hl = new QHBoxLayout(header_);
  hl->setContentsMargins(10, 6, 10, 6);
  hl->setSpacing(8);
  auto *chip = new IconChip(fileTypeIcon(path_, false), ChipTone::Primary, 30, header_);
  chip->setObjectName(QStringLiteral("fileViewerIcon"));
  hl->addWidget(chip);
  auto *names = new QVBoxLayout;
  names->setContentsMargins(0, 0, 0, 0);
  names->setSpacing(0);
  nameLabel_ = new QLabel(header_);
  nameLabel_->setObjectName(QStringLiteral("fileViewerName"));
  nameLabel_->setFont(uiFont(12, QFont::DemiBold));
  metaLabel_ = new QLabel(header_);
  metaLabel_->setObjectName(QStringLiteral("fileViewerMeta"));
  metaLabel_->setFont(uiFont(10));
  {
    QPalette pal = metaLabel_->palette();
    pal.setColor(QPalette::WindowText, theme().textMuted);
    metaLabel_->setPalette(pal);
  }
  names->addWidget(nameLabel_);
  names->addWidget(metaLabel_);
  hl->addLayout(names, 1);

  auto *reloadButton = new IconButton(QStringLiteral("refresh"), 15, header_);
  reloadButton->setObjectName(QStringLiteral("fileViewerReload"));
  reloadButton->setToolTip(QStringLiteral("Reload from disk"));
  auto *openButton = new IconButton(QStringLiteral("external"), 15, header_);
  openButton->setObjectName(QStringLiteral("fileViewerOpenExternal"));
  openButton->setToolTip(QStringLiteral("Open externally"));
  auto *folderButton = new IconButton(QStringLiteral("folder"), 15, header_);
  folderButton->setObjectName(QStringLiteral("fileViewerShowInFolder"));
  folderButton->setToolTip(QStringLiteral("Show in folder"));
  hl->addWidget(reloadButton);
  hl->addWidget(openButton);
  hl->addWidget(folderButton);
  root->addWidget(header_);

  stack_ = new QStackedWidget(this);
  root->addWidget(stack_, 1);

  loadingPage_ = new QWidget(stack_);
  auto *ll = new QVBoxLayout(loadingPage_);
  ll->setContentsMargins(16, 16, 16, 16);
  auto *loadingLabel = new QLabel(QStringLiteral("Loading preview\u2026"), loadingPage_);
  loadingLabel->setAlignment(Qt::AlignCenter);
  loadingLabel->setFont(uiFont(11));
  {
    QPalette pal = loadingLabel->palette();
    pal.setColor(QPalette::WindowText, theme().textMuted);
    loadingLabel->setPalette(pal);
  }
  ll->addStretch(1);
  auto *spinner = new Spinner(Spinner::Size::Md, loadingPage_);
  spinner->start();
  ll->addWidget(spinner, 0, Qt::AlignHCenter);
  ll->addWidget(loadingLabel);
  ll->addStretch(1);
  stack_->addWidget(loadingPage_);

  errorPage_ = new QWidget(stack_);
  auto *el = new QVBoxLayout(errorPage_);
  el->setContentsMargins(24, 24, 24, 24);
  el->addStretch(1);
  el->addWidget(new IconChip(QStringLiteral("circle-alert"), ChipTone::Warning, 44, errorPage_), 0,
                Qt::AlignHCenter);
  errorLabel_ = new QLabel(errorPage_);
  errorLabel_->setObjectName(QStringLiteral("fileViewerError"));
  errorLabel_->setWordWrap(true);
  errorLabel_->setAlignment(Qt::AlignCenter);
  errorLabel_->setFont(uiFont(11));
  errorLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  el->addWidget(errorLabel_);
  el->addStretch(1);
  stack_->addWidget(errorPage_);

  contentHost_ = new QWidget(stack_);
  contentHost_->setObjectName(QStringLiteral("fileViewerContent"));
  contentLayout_ = new QVBoxLayout(contentHost_);
  contentLayout_->setContentsMargins(0, 0, 0, 0);
  contentLayout_->setSpacing(0);
  stack_->addWidget(contentHost_);

  kind_ = classifyFile(path_);
  updateHeader();

  QObject::connect(reloadButton, &IconButton::clicked, this, [this] { reload(); });
  QObject::connect(openButton, &IconButton::clicked, this, [this] { openExternally(); });
  QObject::connect(folderButton, &IconButton::clicked, this, [this] { showInFolder(); });

  watcher_ = new QFileSystemWatcher(this);
  reloadTimer_ = new QTimer(this);
  reloadTimer_->setSingleShot(true);
  reloadTimer_->setInterval(220);
  QObject::connect(reloadTimer_, &QTimer::timeout, this, [this] {
    reloadTimer_->stop();
    startLoad(true);
  });
  QObject::connect(watcher_, &QFileSystemWatcher::fileChanged, this,
                   [this](const QString &) {
                     watchPath();
                     reloadTimer_->start();
                   });
  QObject::connect(watcher_, &QFileSystemWatcher::directoryChanged, this,
                   [this](const QString &) {
                     watchPath();
                     reloadTimer_->start();
                   });
  watchPath();
  startLoad(false);
}

FileViewer::~FileViewer()
{
  stopPlayback();
  if (loadWatcher_) {
    loadWatcher_->disconnect(this);
    loadWatcher_->deleteLater();
    loadWatcher_ = nullptr;
  }
  clearContent();
}

void FileViewer::watchPath()
{
  if (!watcher_) return;
  const QStringList files = watcher_->files();
  if (!files.isEmpty()) watcher_->removePaths(files);
  const QStringList dirs = watcher_->directories();
  if (!dirs.isEmpty()) watcher_->removePaths(dirs);
  const QFileInfo info(path_);
  if (info.exists()) watcher_->addPath(info.absoluteFilePath());
  if (info.absoluteDir().exists()) watcher_->addPath(info.absolutePath());
}

void FileViewer::setPath(const QString &path)
{
  if (path == path_) return;
  stopPlayback();
  clearContent();
  path_ = path;
  kind_ = classifyFile(path_);
  hasPreviousImage_ = false;
  previousImage_ = QImage();
  imageViewer_ = nullptr;
  updateHeader();
  watchPath();
  startLoad(false);
}

void FileViewer::reload()
{
  startLoad(false);
}

void FileViewer::updateHeader()
{
  const QFileInfo info(path_);
  if (nameLabel_) nameLabel_->setText(info.fileName());
  if (metaLabel_) {
    QString meta = QStringLiteral("%1 \u00b7 %2").arg(fileKindLabel(kind_), humanFileSize(info.size()));
    if (info.exists()) meta += QStringLiteral(" \u00b7 ") + info.lastModified().toString(QStringLiteral("MMM d, HH:mm"));
    metaLabel_->setText(meta);
  }
}

void FileViewer::startLoad(bool diskChange)
{
  if (loadWatcher_) {
    loadWatcher_->disconnect(this);
    loadWatcher_->deleteLater();
    loadWatcher_ = nullptr;
  }
  showLoading();
  const quint64 generation = ++loadGeneration_;
  const QString path = path_;
  const FileKind kind = kind_;
  auto *watcher = new LoadWatcher;
  watcher->setParent(this);
  loadWatcher_ = watcher;
  QObject::connect(watcher, &QFutureWatcher<Loaded>::finished, this,
                   [this, watcher, generation, diskChange] {
                     if (generation != loadGeneration_) {
                       watcher->deleteLater();
                       return;
                     }
                     const Loaded loaded = watcher->result();
                     if (loadWatcher_ == watcher) loadWatcher_ = nullptr;
                     watcher->deleteLater();
                     applyLoaded(loaded, diskChange);
                   });
  watcher->setFuture(QtConcurrent::run([path, kind] { return loadFileData(path, kind); }));
}

void FileViewer::clearContent()
{
  if (!contentLayout_) return;
  while (QLayoutItem *item = contentLayout_->takeAt(0)) {
    if (QWidget *w = item->widget()) delete w;
    delete item;
  }
  imageViewer_ = nullptr;
  networkView_ = nullptr;
}

void FileViewer::stopPlayback()
{
  if (imageViewer_) imageViewer_->stopPlayback();
#ifdef LAZYCODER_MULTIMEDIA
  if (mediaPlayer_) {
    QMetaObject::invokeMethod(mediaPlayer_, "stop", Qt::DirectConnection);
    mediaPlayer_.clear();
  }
#endif
  if (networkView_) {
#ifdef LAZYCODER_WEBENGINE
    if (auto *web = qobject_cast<QWebEngineView *>(networkView_.data())) web->stop();
#endif
    networkView_.clear();
  }
}

void FileViewer::showLoading()
{
  clearContent();
  state_ = QStringLiteral("loading");
  if (stack_ && loadingPage_) stack_->setCurrentWidget(loadingPage_);
  emit stateChanged(state_);
}

void FileViewer::showError(const QString &message)
{
  clearContent();
  state_ = QStringLiteral("error");
  if (errorLabel_) errorLabel_->setText(message);
  if (stack_ && errorPage_) stack_->setCurrentWidget(errorPage_);
  emit stateChanged(state_);
}

void FileViewer::showEmpty(const QString &message)
{
  clearContent();
  state_ = QStringLiteral("empty");
  if (errorLabel_) errorLabel_->setText(message);
  if (stack_ && errorPage_) stack_->setCurrentWidget(errorPage_);
  emit stateChanged(state_);
}

void FileViewer::openExternally()
{
  QDesktopServices::openUrl(QUrl::fromLocalFile(path_));
}

void revealInFolder(const QString &path)
{
  const QFileInfo info(path);
  if (!info.exists()) return;
#if defined(Q_OS_WIN)
  QProcess::startDetached(QStringLiteral("explorer.exe"),
                          {QStringLiteral("/select,") + QDir::toNativeSeparators(info.absoluteFilePath())});
#elif defined(Q_OS_MACOS)
  QProcess::startDetached(QStringLiteral("open"),
                          {QStringLiteral("-R"), info.absoluteFilePath()});
#else
  QDesktopServices::openUrl(QUrl::fromLocalFile(info.absolutePath()));
#endif
}

void FileViewer::showInFolder()
{
  revealInFolder(path_);
}

void FileViewer::applyLoaded(const Loaded &loaded, bool diskChange)
{
  lastSize_ = loaded.size;
  lastMtime_ = loaded.mtime;
  updateHeader();

  if (!loaded.error.isEmpty()) {
    showError(loaded.error);
    return;
  }

  // Images keep their widget across disk reloads so the previous frame stays
  // available for the before/after compare view.
  if (loaded.kind == FileKind::Image) {
    if (loaded.image.isNull()) {
      showError(QStringLiteral("Could not display this image."));
      return;
    }
    if (imageViewer_) {
      imageViewer_->setImage(loaded.image, loaded.animated);
    } else {
      clearContent();
      imageViewer_ = new ImageViewer(path_, loaded.image, loaded.animated, contentHost_);
      contentLayout_->addWidget(imageViewer_, 1);
    }
    state_ = QStringLiteral("ready");
    stack_->setCurrentWidget(contentHost_);
    emit stateChanged(state_);
    return;
  }

  clearContent();

  auto addBanner = [this](const QString &text) {
    auto *banner = new QLabel(text, contentHost_);
    banner->setObjectName(QStringLiteral("viewerHint"));
    banner->setWordWrap(true);
    banner->setFont(uiFont(10));
    banner->setContentsMargins(10, 5, 10, 5);
    QPalette pal = banner->palette();
    pal.setColor(QPalette::WindowText, theme().textMuted);
    banner->setPalette(pal);
    contentLayout_->addWidget(banner);
  };

  Q_UNUSED(diskChange);
  switch (loaded.kind) {
  case FileKind::Image:
    break;
  case FileKind::Spreadsheet:
  case FileKind::Csv: {
    if (!loaded.sheet.error.isEmpty()) {
      showError(loaded.sheet.error);
      return;
    }
    if (loaded.sheet.sheets.isEmpty()) {
      showEmpty(QStringLiteral("This spreadsheet has no readable sheets."));
      return;
    }
    contentLayout_->addWidget(makeSpreadsheetViewer(loaded.sheet, contentHost_), 1);
    break;
  }
  case FileKind::Document: {
    if (!loaded.pdfPath.isEmpty()) {
      QWidget *pdf = buildPdfView(loaded.pdfPath, QString(), false);
      if (pdf) {
        contentLayout_->addWidget(pdf, 1);
        break;
      }
    }
    const QString suffix = QFileInfo(path_).suffix().toLower();
    if (suffix == QStringLiteral("docx") && !loaded.word.html.isEmpty()) {
      if (!loaded.hint.isEmpty()) addBanner(loaded.hint);
      contentLayout_->addWidget(makeWordViewer(loaded.word, contentHost_), 1);
    } else if (suffix == QStringLiteral("pptx") && !loaded.presentation.slides.isEmpty()) {
      if (!loaded.hint.isEmpty()) addBanner(loaded.hint);
      contentLayout_->addWidget(makePresentationViewer(loaded.presentation, contentHost_), 1);
    } else {
      showError(loaded.hint.isEmpty()
                    ? QStringLiteral("This document can't be previewed. "
                                     "Install LibreOffice for an exact view, or open it externally.")
                    : loaded.hint);
      return;
    }
    break;
  }
  case FileKind::Pdf: {
    QWidget *pdf = buildPdfView(path_, QString());
    if (pdf) contentLayout_->addWidget(pdf, 1);
    else return;
    break;
  }
  case FileKind::Media: {
    QWidget *media = buildMediaView();
    if (media) contentLayout_->addWidget(media, 1);
    else return;
    break;
  }
  case FileKind::Html: {
    contentLayout_->addWidget(buildHtmlView(loaded.raw), 1);
    if (loaded.truncated) addBanner(QStringLiteral("Showing the first 4 MB of this file."));
    break;
  }
  case FileKind::Markdown: {
    contentLayout_->addWidget(buildMarkdownView(loaded.raw), 1);
    if (loaded.truncated) addBanner(QStringLiteral("Showing the first 4 MB of this file."));
    break;
  }
  case FileKind::Json: {
    contentLayout_->addWidget(buildJsonView(loaded.json, loaded.jsonError, QString::fromUtf8(loaded.raw)), 1);
    break;
  }
  case FileKind::Zip: {
    contentLayout_->addWidget(makeZipViewer(loaded.zip, loaded.zipTruncated, contentHost_), 1);
    break;
  }
  case FileKind::Binary:
  case FileKind::Text: {
    const QFileInfo info(path_);
    contentLayout_->addWidget(
        infoCard(path_, fileTypeIcon(path_, false), info.fileName(),
                 QStringLiteral("%1 \u00b7 %2\n\nThis file type can't be previewed here. "
                                "Open it in its default application to view it.")
                     .arg(fileKindLabel(kind_), humanFileSize(info.size())),
                 contentHost_),
        1);
    break;
  }
  }
  state_ = QStringLiteral("ready");
  stack_->setCurrentWidget(contentHost_);
  emit stateChanged(state_);
}

// --------------------------------------------------------------------- PDF

QWidget *FileViewer::buildPdfView(const QString &file, const QString &message, bool showErrorOnFail)
{
#ifdef LAZYCODER_PDF
  Q_UNUSED(message);
  auto *doc = new QPdfDocument(this);
  doc->load(file);
  if (doc->status() != QPdfDocument::Status::Ready) {
    // Encrypted PDFs fail without a password in Qt PDF; offer the external app.
    QFile probe(file);
    bool encrypted = false;
    if (probe.open(QIODevice::ReadOnly)) {
      const qint64 total = probe.size();
      const QByteArray head = probe.read(4096);
      if (total > 4096 && probe.seek(qMax<qint64>(0, total - 4096)))
        encrypted = head.contains("/Encrypt") || probe.readAll().contains("/Encrypt");
      else
        encrypted = head.contains("/Encrypt");
    }
    if (showErrorOnFail) {
      showError(encrypted
                    ? QStringLiteral("This PDF is password-protected. Open it externally to enter "
                                     "the password.")
                    : QStringLiteral("Could not open this PDF."));
    }
    delete doc;
    return nullptr;
  }
  auto *root = new QWidget(contentHost_);
  root->setObjectName(QStringLiteral("pdfViewer"));
  auto *layout = new QVBoxLayout(root);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  auto *bar = new QWidget(root);
  auto *bl = new QHBoxLayout(bar);
  bl->setContentsMargins(8, 5, 8, 5);
  bl->setSpacing(5);
  auto *prev = new QToolButton(bar);
  prev->setText(QStringLiteral("\u2039"));
  auto *pageSpin = new QSpinBox(bar);
  pageSpin->setObjectName(QStringLiteral("pdfPage"));
  pageSpin->setRange(1, doc->pageCount());
  auto *totalLabel = new QLabel(QStringLiteral("/ %1").arg(doc->pageCount()), bar);
  auto *next = new QToolButton(bar);
  next->setText(QStringLiteral("\u203a"));
  auto *zoomOut = new QToolButton(bar);
  zoomOut->setText(QStringLiteral("\u2212"));
  auto *zoomIn = new QToolButton(bar);
  zoomIn->setText(QStringLiteral("+"));
  auto *fitWidth = new QToolButton(bar);
  fitWidth->setText(QStringLiteral("Fit width"));
  auto *search = new QLineEdit(bar);
  search->setObjectName(QStringLiteral("pdfSearch"));
  search->setPlaceholderText(QStringLiteral("Find in document\u2026"));
  search->setMaximumWidth(170);
  auto *copyText = new QToolButton(bar);
  copyText->setText(QStringLiteral("Copy text"));
  bl->addWidget(prev);
  bl->addWidget(pageSpin);
  bl->addWidget(totalLabel);
  bl->addWidget(next);
  bl->addWidget(zoomOut);
  bl->addWidget(zoomIn);
  bl->addWidget(fitWidth);
  bl->addWidget(search);
  bl->addWidget(copyText);
  bl->addStretch(1);
  layout->addWidget(bar);

  auto *body = new QWidget(root);
  auto *bodyLayout = new QHBoxLayout(body);
  bodyLayout->setContentsMargins(0, 0, 0, 0);
  bodyLayout->setSpacing(0);
  auto *thumbs = new QListWidget(body);
  thumbs->setObjectName(QStringLiteral("pdfThumbs"));
  thumbs->setIconSize(QSize(96, 128));
  thumbs->setFixedWidth(124);
  const int thumbCount = qMin(doc->pageCount(), 200);
  for (int i = 0; i < thumbCount; ++i) {
    const QImage img = doc->render(i, QSize(96, 128));
    auto *item = new QListWidgetItem(QIcon(QPixmap::fromImage(img)),
                                     QString::number(i + 1), thumbs);
    item->setSizeHint(QSize(108, 150));
  }
  bodyLayout->addWidget(thumbs);
  auto *view = new QPdfView(body);
  view->setObjectName(QStringLiteral("pdfView"));
  view->setDocument(doc);
  view->setPageMode(QPdfView::PageMode::SinglePage);
  view->setZoomMode(QPdfView::ZoomMode::FitToWidth);
  bodyLayout->addWidget(view, 1);
  layout->addWidget(body, 1);

  auto jumpTo = [view, pageSpin, thumbs](int page) {
    if (page < 0) return;
    view->pageNavigator()->jump(page, QPointF(), 0);
    if (pageSpin->value() != page + 1) {
      QSignalBlocker block(pageSpin);
      pageSpin->setValue(page + 1);
    }
    if (page < thumbs->count() && thumbs->currentRow() != page) {
      QSignalBlocker block(thumbs);
      thumbs->setCurrentRow(page);
    }
  };
  QObject::connect(prev, &QToolButton::clicked, root,
                   [view, jumpTo] { jumpTo(qMax(0, view->pageNavigator()->currentPage() - 1)); });
  QObject::connect(next, &QToolButton::clicked, root, [view, jumpTo, doc] {
    jumpTo(qMin(doc->pageCount() - 1, view->pageNavigator()->currentPage() + 1));
  });
  QObject::connect(pageSpin, &QSpinBox::valueChanged, root,
                   [jumpTo](int value) { jumpTo(value - 1); });
  QObject::connect(thumbs, &QListWidget::currentRowChanged, root,
                   [jumpTo](int row) {
                     if (row >= 0) jumpTo(row);
                   });
  QObject::connect(view->pageNavigator(), &QPdfPageNavigator::currentPageChanged, root,
                   [pageSpin, thumbs](int page) {
                     if (pageSpin->value() != page + 1) {
                       QSignalBlocker block(pageSpin);
                       pageSpin->setValue(page + 1);
                     }
                     if (page < thumbs->count() && thumbs->currentRow() != page) {
                       QSignalBlocker block(thumbs);
                       thumbs->setCurrentRow(page);
                     }
                   });
  auto zoom = QSharedPointer<double>::create(1.0);
  QObject::connect(zoomIn, &QToolButton::clicked, root, [view, zoom] {
    *zoom = qMin(6.0, *zoom * 1.25);
    view->setZoomMode(QPdfView::ZoomMode::Custom);
    view->setZoomFactor(*zoom);
  });
  QObject::connect(zoomOut, &QToolButton::clicked, root, [view, zoom] {
    *zoom = qMax(0.25, *zoom / 1.25);
    view->setZoomMode(QPdfView::ZoomMode::Custom);
    view->setZoomFactor(*zoom);
  });
  QObject::connect(fitWidth, &QToolButton::clicked, root,
                   [view] { view->setZoomMode(QPdfView::ZoomMode::FitToWidth); });
  QObject::connect(copyText, &QToolButton::clicked, root, [view, doc] {
    const int page = view->pageNavigator()->currentPage();
    QApplication::clipboard()->setText(doc->getAllText(page).text());
  });
  QObject::connect(search, &QLineEdit::returnPressed, root, [search, view, doc, jumpTo] {
    const QString needle = search->text().trimmed();
    if (needle.isEmpty()) return;
    const int start = qMax(0, view->pageNavigator()->currentPage());
    for (int step = 1; step <= doc->pageCount(); ++step) {
      const int page = (start + step) % doc->pageCount();
      if (doc->getAllText(page).text().contains(needle, Qt::CaseInsensitive)) {
        jumpTo(page);
        return;
      }
    }
  });
  Q_UNUSED(message);
  return root;
#else
  QString err;
  QWidget *pdf = makeBuiltinPdfViewer(file, &err, contentHost_);
  if (pdf) return pdf;
  if (showErrorOnFail) {
    const QString why = !message.isEmpty() ? message
                        : !err.isEmpty()   ? err
                                           : QStringLiteral("Could not open this PDF.");
    showError(why);
  }
  return nullptr;
#endif
}

// ------------------------------------------------------------------- Media

QWidget *FileViewer::buildMediaView()
{
  const QFileInfo info(path_);
  const bool video = isVideoSuffix(info.suffix().toLower());
#ifdef LAZYCODER_MULTIMEDIA
  auto *root = new QWidget(contentHost_);
  root->setObjectName(QStringLiteral("mediaViewer"));
  auto *layout = new QVBoxLayout(root);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(6);
  auto *player = new QMediaPlayer(root);
  player->setObjectName(QStringLiteral("mediaPlayer"));
  mediaPlayer_ = player;
  auto *audio = new QAudioOutput(root);
  player->setAudioOutput(audio);
  audio->setVolume(0.8);
  QVideoWidget *videoWidget = nullptr;
  if (video) {
    videoWidget = new QVideoWidget(root);
    videoWidget->setObjectName(QStringLiteral("mediaVideo"));
    videoWidget->setMinimumHeight(220);
    player->setVideoOutput(videoWidget);
    layout->addWidget(videoWidget, 1);
  } else {
    auto *audioCard = new QLabel(QStringLiteral("\u266b  ") + info.fileName(), root);
    audioCard->setAlignment(Qt::AlignCenter);
    audioCard->setFont(uiFont(13, QFont::DemiBold));
    audioCard->setMinimumHeight(140);
    layout->addWidget(audioCard, 1);
  }
  auto *controls = new QWidget(root);
  auto *cl = new QVBoxLayout(controls);
  cl->setContentsMargins(10, 4, 10, 10);
  cl->setSpacing(5);
  auto *seek = new QSlider(Qt::Horizontal, controls);
  seek->setObjectName(QStringLiteral("mediaSeek"));
  seek->setRange(0, 0);
  auto *row = new QHBoxLayout;
  row->setSpacing(6);
  auto *play = new QPushButton(QStringLiteral("Play"), controls);
  play->setObjectName(QStringLiteral("mediaPlay"));
  auto *time = new QLabel(QStringLiteral("0:00 / 0:00"), controls);
  auto *volume = new QSlider(Qt::Horizontal, controls);
  volume->setRange(0, 100);
  volume->setValue(80);
  volume->setMaximumWidth(90);
  auto *speed = new QComboBox(controls);
  speed->addItem(QStringLiteral("0.5\u00d7"), 0.5);
  speed->addItem(QStringLiteral("0.75\u00d7"), 0.75);
  speed->addItem(QStringLiteral("1\u00d7"), 1.0);
  speed->addItem(QStringLiteral("1.25\u00d7"), 1.25);
  speed->addItem(QStringLiteral("1.5\u00d7"), 1.5);
  speed->addItem(QStringLiteral("2\u00d7"), 2.0);
  speed->setCurrentIndex(2);
  auto *fullscreen = new QPushButton(QStringLiteral("Fullscreen"), controls);
  fullscreen->setVisible(video);
  auto *errorLabel = new QLabel(controls);
  errorLabel->setObjectName(QStringLiteral("mediaError"));
  errorLabel->setWordWrap(true);
  errorLabel->setFont(uiFont(10));
  row->addWidget(play);
  row->addWidget(time);
  row->addStretch(1);
  row->addWidget(speed);
  row->addWidget(volume);
  row->addWidget(fullscreen);
  cl->addWidget(seek);
  cl->addLayout(row);
  cl->addWidget(errorLabel);
  layout->addWidget(controls);

  auto formatTime = [](qint64 ms) {
    const qint64 total = ms / 1000;
    return QStringLiteral("%1:%2").arg(total / 60).arg(total % 60, 2, 10, QLatin1Char('0'));
  };
  QObject::connect(play, &QPushButton::clicked, root, [player, play] {
    if (player->playbackState() == QMediaPlayer::PlayingState) {
      player->pause();
    } else {
      player->play();
    }
  });
  QObject::connect(player, &QMediaPlayer::playbackStateChanged, root,
                   [play](QMediaPlayer::PlaybackState state) {
                     play->setText(state == QMediaPlayer::PlayingState ? QStringLiteral("Pause")
                                                                       : QStringLiteral("Play"));
                   });
  QObject::connect(player, &QMediaPlayer::durationChanged, root,
                   [seek](qint64 duration) { seek->setRange(0, int(qMax<qint64>(0, duration))); });
  QObject::connect(player, &QMediaPlayer::positionChanged, root,
                   [seek, time, formatTime](qint64 pos) {
                     if (!seek->isSliderDown()) {
                       QSignalBlocker block(seek);
                       seek->setValue(int(pos));
                     }
                     time->setText(QStringLiteral("%1 / %2").arg(
                         formatTime(pos),
                         formatTime(seek->maximum())));
                   });
  QObject::connect(seek, &QSlider::sliderMoved, root,
                   [player](int value) { player->setPosition(value); });
  QObject::connect(volume, &QSlider::valueChanged, root,
                   [audio](int value) { audio->setVolume(value / 100.0); });
  QObject::connect(speed, &QComboBox::currentIndexChanged, root,
                   [speed, player](int) { player->setPlaybackRate(speed->currentData().toDouble()); });
  QObject::connect(fullscreen, &QPushButton::clicked, root, [videoWidget, fullscreen] {
    if (!videoWidget) return;
    const bool on = !videoWidget->isFullScreen();
    videoWidget->setFullScreen(on);
    fullscreen->setText(on ? QStringLiteral("Exit fullscreen") : QStringLiteral("Fullscreen"));
  });
  QObject::connect(player, &QMediaPlayer::errorOccurred, root,
                   [errorLabel](QMediaPlayer::Error, const QString &errorString) {
                     errorLabel->setText(QStringLiteral("Can't play this file (unsupported codec "
                                                        "or format). Try opening it externally. %1")
                                             .arg(errorString));
                   });
  player->setSource(QUrl::fromLocalFile(path_));
  return root;
#elif defined(LAZYCODER_WEBENGINE)
  const QString src = QUrl::fromLocalFile(path_).toString(QUrl::FullyEncoded);
  const QString html = video
      ? QStringLiteral("<!doctype html><html><body style='margin:0;background:#111;"
                       "display:flex;align-items:center;justify-content:center;height:100vh'>"
                       "<video controls style='max-width:100%;max-height:100%' src='%1'></video>"
                       "</body></html>").arg(src)
      : QStringLiteral("<!doctype html><html><body style='margin:0;background:#111;"
                       "display:flex;align-items:center;justify-content:center;height:100vh'>"
                       "<audio controls style='width:80%' src='%1'></audio></body></html>").arg(src);
  auto *view = new QWebEngineView(contentHost_);
  view->setObjectName(QStringLiteral("mediaWebView"));
  view->settings()->setAttribute(QWebEngineSettings::JavascriptEnabled, false);
  view->settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls, true);
  view->setHtml(html, QUrl::fromLocalFile(info.absolutePath() + QStringLiteral("/")));
  networkView_ = view;
  return view;
#else
  showError(QStringLiteral("Media playback requires the Qt Multimedia module (or a build with "
                           "the embedded browser), which isn't available here. Open the file in "
                           "your default media player."));
  return nullptr;
#endif
}

// ------------------------------------------------------- HTML / Markdown

QWidget *FileViewer::buildHtmlView(const QByteArray &raw)
{
  const QString source = QString::fromUtf8(raw);
  auto *root = new QWidget(contentHost_);
  root->setObjectName(QStringLiteral("htmlViewer"));
  auto *layout = new QVBoxLayout(root);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  auto *bar = new QWidget(root);
  auto *bl = new QHBoxLayout(bar);
  bl->setContentsMargins(8, 4, 8, 4);
  bl->setSpacing(4);
  auto *previewButton = new QToolButton(bar);
  previewButton->setText(QStringLiteral("Preview"));
  previewButton->setCheckable(true);
  previewButton->setChecked(true);
  auto *sourceButton = new QToolButton(bar);
  sourceButton->setText(QStringLiteral("Source"));
  sourceButton->setCheckable(true);
  bl->addWidget(previewButton);
  bl->addWidget(sourceButton);
  bl->addStretch(1);
  layout->addWidget(bar);

  auto *stack = new QStackedWidget(root);
  QWidget *previewPage = nullptr;
#ifdef LAZYCODER_WEBENGINE
  auto *web = new QWebEngineView(stack);
  web->setObjectName(QStringLiteral("htmlWebView"));
  web->settings()->setAttribute(QWebEngineSettings::JavascriptEnabled, false);
  web->settings()->setAttribute(QWebEngineSettings::PluginsEnabled, false);
  web->settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
  web->settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls, false);
  web->setHtml(source, QUrl::fromLocalFile(QFileInfo(path_).absolutePath() + QStringLiteral("/")));
  previewPage = web;
  networkView_ = web;
#else
  auto *browser = new QTextBrowser(stack);
  browser->setOpenLinks(false);
  browser->setHtml(source);
  previewPage = browser;
#endif
  stack->addWidget(previewPage);
  auto *sourceView = new QPlainTextEdit(stack);
  sourceView->setObjectName(QStringLiteral("htmlSource"));
  sourceView->setReadOnly(true);
  sourceView->setFont(codeFont(10));
  sourceView->setPlainText(source);
  stack->addWidget(sourceView);
  layout->addWidget(stack, 1);

  QObject::connect(previewButton, &QToolButton::clicked, root, [previewButton, sourceButton, stack] {
    previewButton->setChecked(true);
    sourceButton->setChecked(false);
    stack->setCurrentIndex(0);
  });
  QObject::connect(sourceButton, &QToolButton::clicked, root, [previewButton, sourceButton, stack] {
    sourceButton->setChecked(true);
    previewButton->setChecked(false);
    stack->setCurrentIndex(1);
  });
  return root;
}

QWidget *FileViewer::buildMarkdownView(const QByteArray &raw)
{
  const QString source = QString::fromUtf8(raw);
  auto *root = new QWidget(contentHost_);
  root->setObjectName(QStringLiteral("markdownViewer"));
  auto *layout = new QVBoxLayout(root);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  auto *bar = new QWidget(root);
  auto *bl = new QHBoxLayout(bar);
  bl->setContentsMargins(8, 4, 8, 4);
  bl->setSpacing(4);
  auto *previewButton = new QToolButton(bar);
  previewButton->setText(QStringLiteral("Preview"));
  previewButton->setCheckable(true);
  previewButton->setChecked(true);
  auto *sourceButton = new QToolButton(bar);
  sourceButton->setText(QStringLiteral("Source"));
  sourceButton->setCheckable(true);
  bl->addWidget(previewButton);
  bl->addWidget(sourceButton);
  bl->addStretch(1);
  layout->addWidget(bar);

  auto *stack = new QStackedWidget(root);
  auto *browser = new QTextBrowser(stack);
  browser->setObjectName(QStringLiteral("markdownPreview"));
  browser->setOpenLinks(false);
  browser->setFrameShape(QFrame::NoFrame);
  browser->document()->setDefaultFont(uiFont(12));
  {
    QPalette pal = browser->palette();
    pal.setColor(QPalette::Base, theme().bgBase);
    pal.setColor(QPalette::Text, theme().textPrimary);
    browser->setPalette(pal);
  }
  MarkdownRenderer renderer(theme());
  renderer.render(browser->document(), source);
  stack->addWidget(browser);
  auto *sourceView = new QPlainTextEdit(stack);
  sourceView->setObjectName(QStringLiteral("markdownSource"));
  sourceView->setReadOnly(true);
  sourceView->setFont(codeFont(10));
  sourceView->setPlainText(source);
  stack->addWidget(sourceView);
  layout->addWidget(stack, 1);

  QObject::connect(previewButton, &QToolButton::clicked, root, [previewButton, sourceButton, stack] {
    previewButton->setChecked(true);
    sourceButton->setChecked(false);
    stack->setCurrentIndex(0);
  });
  QObject::connect(sourceButton, &QToolButton::clicked, root, [previewButton, sourceButton, stack] {
    sourceButton->setChecked(true);
    previewButton->setChecked(false);
    stack->setCurrentIndex(1);
  });
  return root;
}

// -------------------------------------------------------------------- JSON

QWidget *FileViewer::buildJsonView(const QJsonDocument &doc, const QString &error,
                                   const QString &rawExcerpt)
{
  auto *root = new QWidget(contentHost_);
  root->setObjectName(QStringLiteral("jsonViewer"));
  auto *layout = new QVBoxLayout(root);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  if (!error.isEmpty()) {
    auto *label = new QLabel(error, root);
    label->setObjectName(QStringLiteral("jsonError"));
    label->setWordWrap(true);
    label->setFont(uiFont(11));
    label->setContentsMargins(10, 8, 10, 4);
    layout->addWidget(label);
    auto *raw = new QPlainTextEdit(root);
    raw->setObjectName(QStringLiteral("jsonSource"));
    raw->setReadOnly(true);
    raw->setFont(codeFont(10));
    raw->setPlainText(rawExcerpt);
    layout->addWidget(raw, 1);
    return root;
  }
  auto *tree = new QTreeWidget(root);
  tree->setObjectName(QStringLiteral("jsonTree"));
  tree->setColumnCount(2);
  tree->setHeaderLabels({QStringLiteral("Key"), QStringLiteral("Value")});
  tree->setAlternatingRowColors(true);
  tree->setUniformRowHeights(true);
  int items = 0;
  if (doc.isObject()) {
    const QJsonObject obj = doc.object();
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
      if (items >= 20000) break;
      auto *child = new QTreeWidgetItem(tree);
      child->setText(0, it.key());
      if (it.value().isObject()) {
        child->setText(1, QStringLiteral("{ %1 }").arg(it.value().toObject().size()));
        ++items;
        fillJsonTree(child, it.value(), 1, &items, 20000);
      } else if (it.value().isArray()) {
        child->setText(1, QStringLiteral("[ %1 ]").arg(it.value().toArray().size()));
        ++items;
        fillJsonTree(child, it.value(), 1, &items, 20000);
      } else {
        child->setText(1, jsonScalarText(it.value()));
        ++items;
      }
    }
  } else if (doc.isArray()) {
    fillJsonTree(tree->invisibleRootItem(), doc.array(), 0, &items, 20000);
  } else {
    auto *child = new QTreeWidgetItem(tree);
    child->setText(0, QStringLiteral("value"));
    child->setText(1, jsonScalarText(doc.toVariant().toJsonValue()));
  }
  tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
  tree->expandToDepth(1);
  layout->addWidget(tree, 1);
  if (items >= 20000) {
    auto *note = new QLabel(QStringLiteral("Large JSON: only the first 20,000 nodes are shown."), root);
    note->setFont(uiFont(10));
    note->setContentsMargins(8, 4, 8, 4);
    layout->addWidget(note);
  }
  return root;
}

} // namespace lazycoder

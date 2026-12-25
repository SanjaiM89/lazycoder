// Custom Home background: managed image files, staged imports, and the
// preview state shared by Settings and the Home screen. Image bytes never go
// into settings.json; it stores only a validated managed filename.
#pragma once

#include <QImage>
#include <QObject>
#include <QString>

#include <functional>

class QPainter;

namespace lazycoder {

class BackgroundStore : public QObject {
  Q_OBJECT
public:
  static BackgroundStore &instance();

  // Persisted background names are content-addressed files created by
  // commitSelection(). Staged names are short-lived drafts created by
  // stageImport(); they are never accepted from settings.json.
  static bool validManagedName(const QString &name);
  static bool validStagedName(const QString &name);

  // Absolute path for a managed or staged name inside backgrounds/, or empty
  // when the name is invalid or the file is missing.
  QString resolve(const QString &name) const;

  QString activePath() const { return activePath_; }
  QString persistedManagedName() const { return persistedManaged_; }
  int dim() const { return dim_; }
  bool focused() const { return focused_; }
  bool hasCustomBackground() const { return !activePath_.isEmpty(); }

  // Applies saved settings. When a different managed file was active before
  // (switching, removing, or Reset all settings), the old file is removed.
  // First initialization only records the saved selection.
  void setFromSettings(const QString &managedName, int dim, bool focused);

  // Live preview used by Settings and generated drafts. absolutePath may be
  // empty (built-in background) or point at a staged/managed file.
  void previewPath(const QString &absolutePath, int dim, bool focused);

  // Validates, decodes, auto-orients, bounds, and re-encodes a user image to
  // WebP in backgrounds/. Returns the staged name, or empty with *error set.
  QString stageImport(const QString &sourcePath, QString *error = nullptr);

  // Same validation and re-encode pipeline for image bytes returned by the
  // Images API, so generated files follow the same managed/staged rules and
  // never bypass size, format, or decode checks.
  QString stageImage(const QByteArray &bytes, QString *error = nullptr);

  // Removes a staged draft; safe to call with an empty or final name.
  void discardStaged(const QString &name);

  // Commits the dialog's selection: empty -> built-in; staged -> promoted to
  // a content-addressed bg-*.webp; managed -> kept. Returns the managed name
  // to persist, or empty with *error set. On success the previous persisted
  // file is removed.
  QString commitSelection(const QString &choice, QString *error = nullptr);

signals:
  void changed();

private:
  BackgroundStore() = default;
  QString backgroundsDir() const;
  QString stagedPath(const QString &name) const;
  QString managedPath(const QString &name) const;
  void publish(const QString &path, int dim, bool focused);
  void removeManaged(const QString &name);

  QString activePath_;
  QString persistedManaged_;
  int dim_ = 50;
  bool focused_ = true;
  bool initialized_ = false;
};

// Draws source into target with centered cover-cropping. The caller owns any
// rounded clipping. Shared by the Home canvas and the Settings preview.
void paintImageCover(QPainter &painter, const QRectF &target, const QImage &source);

} // namespace lazycoder

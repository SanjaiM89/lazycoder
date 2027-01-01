// Internal building blocks of the shared FileViewer. Each factory returns a
// self-contained widget that owns no file handles; the FileViewer shell
// handles loading, errors and lifecycle.
#pragma once

#include "ui/fileparsers.h"

#include <QImage>
#include <QVector>
#include <QWidget>

namespace lazycoder {

// Zoomable image canvas: fit / 100% / wheel zoom to cursor / drag pan /
// rotate / checkerboard / info / previous-next siblings / before-after compare.
class ImageViewer : public QWidget {
public:
  ImageViewer(const QString &path, const QImage &image, bool animated, QWidget *parent = nullptr);
  ~ImageViewer() override;

  void setImage(const QImage &image, bool animated);
  QImage currentImage() const;
  void setZoom(double factor); // 0 = fit
  double zoom() const;
  void rotateBy(int degrees);
  bool isAnimated() const;
  void stopPlayback();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  class Canvas;
  class Impl;
  Impl *d = nullptr;
};

QWidget *makeSpreadsheetViewer(const SpreadsheetData &data, QWidget *parent = nullptr);
QWidget *makePresentationViewer(const PresentationData &data, QWidget *parent = nullptr);
QWidget *makeWordViewer(const WordDocument &doc, QWidget *parent = nullptr);
QWidget *makeZipViewer(const QVector<ZipEntryInfo> &entries, bool truncated, QWidget *parent = nullptr);
// Fallback PDF viewer used when Qt6::Pdf is not compiled into the build.
// Uses poppler's pdftoppm/pdftotext when available at runtime, otherwise the
// built-in pure-Qt/zlib PdfDoc renderer. Returns nullptr and sets *errorOut on
// failure (missing, corrupt, or password-protected PDF).
QWidget *makeBuiltinPdfViewer(const QString &file, QString *errorOut = nullptr,
                              QWidget *parent = nullptr);

} // namespace lazycoder

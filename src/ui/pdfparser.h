// Off-thread bounded PDF parser and software renderer fallback used when
// Qt6::Pdf is not compiled into the build (and when poppler's pdftoppm is
// unavailable at runtime). Treats every input as hostile: bounded file size,
// stream inflation caps, object/page limits, and bounded recursion depth.
#pragma once

#include <QByteArray>
#include <QImage>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

namespace lazycoder {

struct PdfRenderResult {
  QImage image;
  QString error;
};

class PdfDoc {
public:
  PdfDoc();
  ~PdfDoc();

  PdfDoc(const PdfDoc &) = delete;
  PdfDoc &operator=(const PdfDoc &) = delete;
  PdfDoc(PdfDoc &&) noexcept;
  PdfDoc &operator=(PdfDoc &&) noexcept;

  // Loads and parses the PDF structure from disk. Never runs scripts.
  bool load(const QString &path, QString *error = nullptr);
  bool loadBytes(const QByteArray &data, QString *error = nullptr);

  bool isValid() const;
  bool isEncrypted() const;
  int pageCount() const;
  QSizeF pagePointSize(int pageIndex) const;
  // Extracts readable text for search and clipboard copy.
  QString pageText(int pageIndex) const;
  // Renders a page into a crisp RGB image fitting targetPixelSize (preserving aspect).
  QImage renderPage(int pageIndex, const QSize &targetPixelSize) const;
  // Renders a page at the given zoom scale (1.0 = 96 DPI / 72 pt = 1.333 px/pt).
  QImage renderPageScaled(int pageIndex, double scale) const;

  static bool fileLooksEncrypted(const QString &path);
  static bool bytesLookEncrypted(const QByteArray &bytes);

private:
  struct Impl;
  Impl *d = nullptr;
};

} // namespace lazycoder

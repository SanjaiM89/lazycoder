#include "ui/fileviewerparts.h"

#include "ui/pdfparser.h"
#include "ui/widgets.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHash>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPixmap>
#include <QProcess>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSharedPointer>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace lazycoder {

namespace {

// ------------------------------------------------ Optional Poppler CLI backend

struct PopplerTools {
  QString pdftoppm;
  QString pdftotext;
  QString pdfinfo;
  bool hasRender() const { return !pdftoppm.isEmpty() && !pdfinfo.isEmpty(); }
};

PopplerTools findPoppler()
{
  PopplerTools t;
  t.pdftoppm = QStandardPaths::findExecutable(QStringLiteral("pdftoppm"));
  t.pdftotext = QStandardPaths::findExecutable(QStringLiteral("pdftotext"));
  t.pdfinfo = QStandardPaths::findExecutable(QStringLiteral("pdfinfo"));
  return t;
}

int popplerPageCount(const QString &pdfinfo, const QString &file, bool *encrypted)
{
  *encrypted = false;
  QProcess proc;
  proc.start(pdfinfo, {file});
  if (!proc.waitForStarted(3000) || !proc.waitForFinished(8000)) {
    proc.kill();
    proc.waitForFinished(1000);
    return 0;
  }
  const QString out = QString::fromUtf8(proc.readAllStandardOutput());
  const QString err = QString::fromUtf8(proc.readAllStandardError());
  if (err.contains(QStringLiteral("Incorrect password"), Qt::CaseInsensitive)
      || out.contains(QStringLiteral("Encrypted:      yes"), Qt::CaseInsensitive)) {
    *encrypted = true;
    return 0;
  }
  for (const QString &line : out.split(QLatin1Char('\n'))) {
    if (line.startsWith(QStringLiteral("Pages:"))) {
      bool ok = false;
      const int n = line.mid(6).trimmed().toInt(&ok);
      if (ok && n > 0) return qMin(n, 500);
    }
  }
  return 0;
}

QImage popplerRenderPage(const QString &pdftoppm, const QString &file, int pageIndex, int dpi)
{
  QTemporaryDir temp;
  if (!temp.isValid()) return {};
  const QString prefix = temp.filePath(QStringLiteral("p"));
  const QString pageStr = QString::number(pageIndex + 1);
  QProcess proc;
  proc.start(pdftoppm, {QStringLiteral("-png"), QStringLiteral("-r"), QString::number(dpi),
                        QStringLiteral("-f"), pageStr, QStringLiteral("-l"), pageStr,
                        QStringLiteral("-singlefile"), file, prefix});
  if (!proc.waitForStarted(3000) || !proc.waitForFinished(15000)) {
    proc.kill();
    proc.waitForFinished(1000);
    return {};
  }
  const QString pngPath = prefix + QStringLiteral(".png");
  if (!QFileInfo::exists(pngPath)) return {};
  return QImage(pngPath);
}

QString popplerPageText(const QString &pdftotext, const QString &file, int pageIndex)
{
  if (pdftotext.isEmpty()) return {};
  const QString pageStr = QString::number(pageIndex + 1);
  QProcess proc;
  proc.start(pdftotext, {QStringLiteral("-f"), pageStr, QStringLiteral("-l"), pageStr,
                         QStringLiteral("-layout"), file, QStringLiteral("-")});
  if (!proc.waitForStarted(3000) || !proc.waitForFinished(8000)) {
    proc.kill();
    proc.waitForFinished(1000);
    return {};
  }
  return QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
}

// ------------------------------------------------------------ Viewer State

struct PdfBackendState {
  QString file;
  bool usePoppler = false;
  PopplerTools poppler;
  PdfDoc doc;
  int pageCount = 0;
  int currentPage = 0;
  double zoom = 1.0;
  bool fitWidth = true;
  QHash<int, QString> textCache;

  QImage render(int pageIndex, double scale)
  {
    if (usePoppler) {
      const int dpi = qBound(36, qRound(scale * 96.0), 300);
      QImage img = popplerRenderPage(poppler.pdftoppm, file, pageIndex, dpi);
      if (!img.isNull()) return img;
    }
    return doc.renderPageScaled(pageIndex, scale);
  }

  QImage renderThumb(int pageIndex)
  {
    if (usePoppler) {
      QImage img = popplerRenderPage(poppler.pdftoppm, file, pageIndex, 36);
      if (!img.isNull())
        return img.scaled(96, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    return doc.renderPage(pageIndex, QSize(96, 128));
  }

  QSizeF pagePointSize(int pageIndex) const
  {
    if (doc.isValid() && pageIndex < doc.pageCount()) return doc.pagePointSize(pageIndex);
    return QSizeF(612, 792);
  }

  QString pageText(int pageIndex)
  {
    if (const auto it = textCache.constFind(pageIndex); it != textCache.constEnd())
      return it.value();
    QString text;
    if (usePoppler && !poppler.pdftotext.isEmpty())
      text = popplerPageText(poppler.pdftotext, file, pageIndex);
    if (text.isEmpty() && doc.isValid())
      text = doc.pageText(pageIndex);
    textCache.insert(pageIndex, text);
    return text;
  }
};

class PdfScrollArea : public QScrollArea {
public:
  explicit PdfScrollArea(QWidget *parent = nullptr) : QScrollArea(parent) {}
  std::function<void()> onResized;
  std::function<void(int)> onPageStep;

protected:
  void resizeEvent(QResizeEvent *event) override
  {
    QScrollArea::resizeEvent(event);
    if (onResized) onResized();
  }
  void keyPressEvent(QKeyEvent *event) override
  {
    if (onPageStep) {
      if (event->key() == Qt::Key_PageDown) {
        onPageStep(1);
        return;
      }
      if (event->key() == Qt::Key_PageUp) {
        onPageStep(-1);
        return;
      }
    }
    QScrollArea::keyPressEvent(event);
  }
};

} // namespace

QWidget *makeBuiltinPdfViewer(const QString &file, QString *errorOut, QWidget *parent)
{
  if (errorOut) errorOut->clear();
  auto state = QSharedPointer<PdfBackendState>::create();
  state->file = file;

  if (PdfDoc::fileLooksEncrypted(file)) {
    if (errorOut) {
      *errorOut = QStringLiteral("This PDF is password-protected. Open it externally to enter "
                                 "the password.");
    }
    return nullptr;
  }

  // Prefer poppler's pdftoppm when installed at runtime for pixel-exact fonts & graphics,
  // and always fall back to the built-in pure-Qt/zlib PdfDoc parser & renderer.
  const PopplerTools poppler = findPoppler();
  if (poppler.hasRender()) {
    bool encrypted = false;
    const int popplerPages = popplerPageCount(poppler.pdfinfo, file, &encrypted);
    if (encrypted) {
      if (errorOut) {
        *errorOut = QStringLiteral("This PDF is password-protected. Open it externally to enter "
                                   "the password.");
      }
      return nullptr;
    }
    if (popplerPages > 0) {
      state->usePoppler = true;
      state->poppler = poppler;
      state->pageCount = popplerPages;
      QString unusedErr;
      state->doc.load(file, &unusedErr); // Optional: used for page sizes & text fallback
    }
  }

  if (!state->usePoppler) {
    QString err;
    if (!state->doc.load(file, &err)) {
      if (errorOut) *errorOut = err.isEmpty() ? QStringLiteral("Could not open this PDF.") : err;
      return nullptr;
    }
    state->pageCount = state->doc.pageCount();
  }

  if (state->pageCount <= 0) {
    if (errorOut) *errorOut = QStringLiteral("Could not open this PDF.");
    return nullptr;
  }

  auto *root = new QWidget(parent);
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
  prev->setToolTip(QStringLiteral("Previous page"));
  auto *pageSpin = new QSpinBox(bar);
  pageSpin->setObjectName(QStringLiteral("pdfPage"));
  pageSpin->setRange(1, state->pageCount);
  auto *totalLabel = new QLabel(QStringLiteral("/ %1").arg(state->pageCount), bar);
  auto *next = new QToolButton(bar);
  next->setText(QStringLiteral("\u203a"));
  next->setToolTip(QStringLiteral("Next page"));
  auto *zoomOut = new QToolButton(bar);
  zoomOut->setText(QStringLiteral("\u2212"));
  zoomOut->setToolTip(QStringLiteral("Zoom out"));
  auto *zoomIn = new QToolButton(bar);
  zoomIn->setText(QStringLiteral("+"));
  zoomIn->setToolTip(QStringLiteral("Zoom in"));
  auto *zoomLabel = new QLabel(QStringLiteral("Fit"), bar);
  zoomLabel->setMinimumWidth(40);
  zoomLabel->setAlignment(Qt::AlignCenter);
  auto *fitWidth = new QToolButton(bar);
  fitWidth->setText(QStringLiteral("Fit width"));
  auto *search = new QLineEdit(bar);
  search->setObjectName(QStringLiteral("pdfSearch"));
  search->setPlaceholderText(QStringLiteral("Find in document\u2026"));
  search->setClearButtonEnabled(true);
  search->setMaximumWidth(170);
  auto *copyText = new QToolButton(bar);
  copyText->setText(QStringLiteral("Copy text"));
  bl->addWidget(prev);
  bl->addWidget(pageSpin);
  bl->addWidget(totalLabel);
  bl->addWidget(next);
  bl->addWidget(zoomOut);
  bl->addWidget(zoomIn);
  bl->addWidget(zoomLabel);
  bl->addWidget(fitWidth);
  bl->addWidget(search);
  bl->addWidget(copyText);
  bl->addStretch(1);
  layout->addWidget(bar);

  if (!state->usePoppler) {
    auto *note = new QLabel(
        QStringLiteral("Built-in PDF preview (install qt6-pdf-dev or poppler-utils for full "
                       "fidelity on complex layouts)."),
        root);
    note->setObjectName(QStringLiteral("viewerHint"));
    note->setWordWrap(true);
    note->setFont(uiFont(10));
    note->setContentsMargins(10, 4, 10, 4);
    QPalette pal = note->palette();
    pal.setColor(QPalette::WindowText, theme().textMuted);
    note->setPalette(pal);
    layout->addWidget(note);
  }

  auto *body = new QWidget(root);
  auto *bodyLayout = new QHBoxLayout(body);
  bodyLayout->setContentsMargins(0, 0, 0, 0);
  bodyLayout->setSpacing(0);

  auto *thumbs = new QListWidget(body);
  thumbs->setObjectName(QStringLiteral("pdfThumbs"));
  thumbs->setIconSize(QSize(96, 128));
  thumbs->setFixedWidth(124);
  const int thumbCount = qMin(state->pageCount, state->usePoppler ? 40 : 120);
  for (int i = 0; i < thumbCount; ++i) {
    const QImage img = state->renderThumb(i);
    QPixmap pix = img.isNull() ? QPixmap(72, 96) : QPixmap::fromImage(img);
    if (img.isNull()) pix.fill(Qt::white);
    auto *item = new QListWidgetItem(QIcon(pix), QString::number(i + 1), thumbs);
    item->setSizeHint(QSize(108, 150));
  }
  bodyLayout->addWidget(thumbs);

  auto *scroll = new PdfScrollArea(body);
  scroll->setObjectName(QStringLiteral("pdfView"));
  scroll->setAlignment(Qt::AlignCenter);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setBackgroundRole(QPalette::Dark);
  auto *pageLabel = new QLabel(scroll);
  pageLabel->setObjectName(QStringLiteral("pdfPageImage"));
  pageLabel->setAlignment(Qt::AlignCenter);
  pageLabel->setMargin(12);
  scroll->setWidget(pageLabel);
  bodyLayout->addWidget(scroll, 1);
  layout->addWidget(body, 1);

  auto renderCurrent = [state, scroll, pageLabel, zoomLabel, prev, next]() {
    if (state->pageCount <= 0) return;
    const int page = qBound(0, state->currentPage, state->pageCount - 1);
    double scale = state->zoom;
    if (state->fitWidth) {
      const QSizeF pt = state->pagePointSize(page);
      const int availW = qMax(180, scroll->viewport()->width() - 36);
      const double pxPerPt = availW / qMax(1.0, pt.width());
      scale = qBound(0.25, pxPerPt * (72.0 / 96.0), 4.0);
      state->zoom = scale;
      zoomLabel->setText(QStringLiteral("Fit"));
    } else {
      zoomLabel->setText(QStringLiteral("%1%").arg(qRound(scale * 100.0)));
    }
    const qreal dpr = pageLabel->devicePixelRatioF();
    const QImage img = state->render(page, scale * qBound(1.0, dpr, 2.0));
    if (!img.isNull()) {
      QPixmap pix = QPixmap::fromImage(img);
      pix.setDevicePixelRatio(qBound(1.0, dpr, 2.0));
      pageLabel->setPixmap(pix);
      pageLabel->adjustSize();
    } else {
      pageLabel->setText(QStringLiteral("Could not render page %1.").arg(page + 1));
    }
    prev->setEnabled(page > 0);
    next->setEnabled(page + 1 < state->pageCount);
  };

  auto jumpTo = [state, pageSpin, thumbs, renderCurrent](int page) {
    if (state->pageCount <= 0) return;
    page = qBound(0, page, state->pageCount - 1);
    state->currentPage = page;
    if (pageSpin->value() != page + 1) {
      QSignalBlocker block(pageSpin);
      pageSpin->setValue(page + 1);
    }
    if (page < thumbs->count() && thumbs->currentRow() != page) {
      QSignalBlocker block(thumbs);
      thumbs->setCurrentRow(page);
    }
    renderCurrent();
  };

  scroll->onResized = [state, renderCurrent] {
    if (state->fitWidth) renderCurrent();
  };
  scroll->onPageStep = [state, jumpTo](int delta) { jumpTo(state->currentPage + delta); };

  QObject::connect(prev, &QToolButton::clicked, root,
                   [state, jumpTo] { jumpTo(state->currentPage - 1); });
  QObject::connect(next, &QToolButton::clicked, root,
                   [state, jumpTo] { jumpTo(state->currentPage + 1); });
  QObject::connect(pageSpin, &QSpinBox::valueChanged, root,
                   [jumpTo](int value) { jumpTo(value - 1); });
  QObject::connect(thumbs, &QListWidget::currentRowChanged, root, [jumpTo](int row) {
    if (row >= 0) jumpTo(row);
  });
  QObject::connect(zoomIn, &QToolButton::clicked, root, [state, renderCurrent] {
    state->fitWidth = false;
    state->zoom = qMin(4.0, state->zoom * 1.25);
    renderCurrent();
  });
  QObject::connect(zoomOut, &QToolButton::clicked, root, [state, renderCurrent] {
    state->fitWidth = false;
    state->zoom = qMax(0.25, state->zoom / 1.25);
    renderCurrent();
  });
  QObject::connect(fitWidth, &QToolButton::clicked, root, [state, renderCurrent] {
    state->fitWidth = true;
    renderCurrent();
  });
  QObject::connect(copyText, &QToolButton::clicked, root, [state] {
    const QString text = state->pageText(state->currentPage);
    QApplication::clipboard()->setText(text);
  });
  QObject::connect(search, &QLineEdit::returnPressed, root, [search, state, jumpTo] {
    const QString needle = search->text().trimmed();
    if (needle.isEmpty()) return;
    const int start = qBound(0, state->currentPage, state->pageCount - 1);
    for (int step = 1; step <= state->pageCount; ++step) {
      const int page = (start + step) % state->pageCount;
      if (state->pageText(page).contains(needle, Qt::CaseInsensitive)) {
        jumpTo(page);
        return;
      }
    }
  });

  jumpTo(0);
  return root;
}

} // namespace lazycoder

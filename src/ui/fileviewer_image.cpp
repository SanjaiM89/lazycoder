#include "ui/fileviewerparts.h"

#include "ui/filepreview.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QMovie>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>

namespace lazycoder {

namespace {

QStringList imageSiblings(const QString &path)
{
  static const QStringList suffixes{
      QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("webp"),
      QStringLiteral("gif"), QStringLiteral("bmp"), QStringLiteral("ico"), QStringLiteral("svg"),
      QStringLiteral("avif"), QStringLiteral("tif"), QStringLiteral("tiff")};
  QFileInfo info(path);
  QDir dir = info.absoluteDir();
  QStringList out;
  const QStringList names = dir.entryList(QDir::Files | QDir::Readable, QDir::Name);
  for (const QString &name : names) {
    if (suffixes.contains(QFileInfo(name).suffix().toLower()))
      out.append(dir.absoluteFilePath(name));
  }
  if (!out.contains(info.absoluteFilePath()))
    out.append(info.absoluteFilePath());
  return out;
}

QImage loadBoundedImage(const QString &path, int maxDim = 4096)
{
  QImageReader reader(path);
  reader.setAutoTransform(true);
  const QSize size = reader.size();
  if (size.isValid() && size.width() > 0 && size.height() > 0) {
    if (qint64(size.width()) * qint64(size.height()) > 48LL * 1000 * 1000) return {};
    if (qMax(size.width(), size.height()) > maxDim)
      reader.setScaledSize(size.scaled(maxDim, maxDim, Qt::KeepAspectRatio));
  }
  return reader.read();
}

} // namespace

// ------------------------------------------------------------------ Canvas

class ImageViewer::Canvas : public QWidget {
public:
  explicit Canvas(QWidget *parent = nullptr) : QWidget(parent)
  {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::OpenHandCursor);
  }

  void setImage(const QImage &image)
  {
    image_ = image;
    scaledCache_ = QPixmap();
    scaledFor_ = 0.0;
    update();
  }
  void setMovieFrame(const QPixmap &frame)
  {
    movieFrame_ = frame;
    scaledCache_ = QPixmap();
    scaledFor_ = 0.0;
    update();
  }
  QSize sourceSize() const
  {
    if (movieFrame_.isNull()) return image_.size();
    return movieFrame_.size();
  }
  bool hasImage() const { return !image_.isNull() || !movieFrame_.isNull(); }

  double scale = 1.0;
  bool compareOn = false;
  QImage previous;
  double compareSplit = 0.5; // 0..1 left side = previous
  int rotateDegrees = 0;

  void setSourceImage(const QImage &image)
  {
    image_ = image;
    scaledCache_ = QPixmap();
    scaledFor_ = 0.0;
    update();
  }
  const QImage &sourceImage() const { return image_; }
  bool movieMode = false;

  QSize canvasSize() const
  {
    const QSize s = sourceSize();
    return QSize(qMax(1, qRound(s.width() * scale)), qMax(1, qRound(s.height() * scale)));
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    // Checkerboard behind transparent images.
    const int cell = 12;
    const QColor a = theme().bgBase.lighter(112);
    const QColor b = theme().bgBase.lighter(122);
    for (int y = 0; y < height(); y += cell) {
      for (int x = 0; x < width(); x += cell) {
        p.fillRect(x, y, cell, cell, ((x / cell + y / cell) & 1) ? a : b);
      }
    }
    if (!hasImage()) return;
    const QPixmap pixmap = scaledPixmap();
    if (pixmap.isNull()) return;
    const QPoint origin(qMax(0, (width() - pixmap.width()) / 2),
                        qMax(0, (height() - pixmap.height()) / 2));
    if (compareOn && !previous.isNull()) {
      const int splitX = origin.x() + int(pixmap.width() * compareSplit);
      const QRect leftRect(origin, QSize(qMax(0, splitX - origin.x()), pixmap.height()));
      const QRect rightRect(origin + QPoint(qMax(0, splitX - origin.x()), 0),
                            QSize(qMax(0, origin.x() + pixmap.width() - splitX), pixmap.height()));
      const QPixmap oldPix = QPixmap::fromImage(
          previous.scaled(pixmap.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
      p.save();
      p.setClipRect(leftRect);
      p.drawPixmap(origin, oldPix);
      p.restore();
      p.save();
      p.setClipRect(rightRect);
      p.drawPixmap(origin, pixmap);
      p.restore();
      p.setPen(QPen(theme().accent, 2));
      p.drawLine(splitX, origin.y(), splitX, origin.y() + pixmap.height());
      p.setFont(uiFont(9));
      p.setPen(theme().textPrimary);
      p.drawText(leftRect.adjusted(6, 6, 0, 0), Qt::AlignLeft | Qt::AlignTop,
                 QStringLiteral("Before"));
      p.drawText(rightRect.adjusted(0, 6, -6, 0), Qt::AlignRight | Qt::AlignTop,
                 QStringLiteral("After"));
    } else {
      p.drawPixmap(origin, pixmap);
    }
    if (!hasFocus()) return;
    Q_UNUSED(p);
  }

  QPixmap scaledPixmap()
  {
    if (qFuzzyCompare(scaledFor_, scale) && !scaledCache_.isNull()) return scaledCache_;
    const QSize target = canvasSize();
    QImage src = movieMode ? movieFrame_.toImage() : image_;
    if (src.isNull()) return {};
    if (movieMode)
      scaledCache_ = movieFrame_.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    else
      scaledCache_ = QPixmap::fromImage(
          src.scaled(target, Qt::KeepAspectRatio, scale < 3.0 ? Qt::SmoothTransformation
                                                              : Qt::FastTransformation));
    scaledFor_ = scale;
    return scaledCache_;
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    setFocus();
    if (compareOn && event->button() == Qt::LeftButton) {
      if (!draggingCompare_) {
        draggingCompare_ = true;
        updateCompareSplit(event->pos());
        return;
      }
    }
    if (event->button() == Qt::LeftButton) {
      dragging_ = true;
      lastPos_ = event->globalPosition().toPoint();
      setCursor(Qt::ClosedHandCursor);
    }
  }
  void mouseMoveEvent(QMouseEvent *event) override
  {
    if (draggingCompare_) {
      updateCompareSplit(event->pos());
      return;
    }
    if (dragging_) {
      const QPoint delta = event->globalPosition().toPoint() - lastPos_;
      lastPos_ = event->globalPosition().toPoint();
      if (QScrollArea *area = qobject_cast<QScrollArea *>(parentWidget()->parentWidget())) {
        area->horizontalScrollBar()->setValue(area->horizontalScrollBar()->value() - delta.x());
        area->verticalScrollBar()->setValue(area->verticalScrollBar()->value() - delta.y());
      }
    }
    if (compareOn && !previous.isNull()) setCursor(Qt::SplitHCursor);
  }
  void mouseReleaseEvent(QMouseEvent *) override
  {
    dragging_ = false;
    draggingCompare_ = false;
    setCursor(compareOn ? Qt::SplitHCursor : Qt::OpenHandCursor);
  }
private:
  void updateCompareSplit(const QPoint &pos)
  {
    const QSize src = sourceSize();
    const QSize c = canvasSize();
    const int originX = qMax(0, (width() - c.width()) / 2);
    const int imageW = qMax(1, qRound(src.width() * scale));
    compareSplit = qBound(0.0, double(pos.x() - originX) / double(imageW), 1.0);
    update();
  }

  QImage image_;
  QPixmap movieFrame_;
  mutable QPixmap scaledCache_;
  mutable double scaledFor_ = -1.0;
  bool dragging_ = false;
  bool draggingCompare_ = false;
  QPoint lastPos_;
};

// --------------------------------------------------------------------- Impl

class ImageViewer::Impl {
public:
  Impl(ImageViewer *q, const QString &path, const QImage &image, bool animated)
      : q(q), path(path), animated(animated)
  {
    auto *root = new QVBoxLayout(q);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *bar = new QWidget(q);
    bar->setObjectName(QStringLiteral("imageToolbar"));
    auto *bl = new QHBoxLayout(bar);
    bl->setContentsMargins(8, 6, 8, 6);
    bl->setSpacing(4);
    auto addButton = [&](const QString &text, const QString &tip, const QString &obj = QString()) {
      auto *button = new QToolButton(bar);
      button->setText(text);
      button->setToolTip(tip);
      button->setAutoRaise(true);
      button->setFont(uiFont(11));
      if (!obj.isEmpty()) button->setObjectName(obj);
      bl->addWidget(button);
      return button;
    };
    auto *fit = addButton(QStringLiteral("Fit"), QStringLiteral("Fit to window"),
                          QStringLiteral("imageFit"));
    auto *actual = addButton(QStringLiteral("100%"), QStringLiteral("Actual size"),
                             QStringLiteral("imageActual"));
    auto *zoomOut = addButton(QStringLiteral("\u2212"), QStringLiteral("Zoom out"));
    auto *zoomIn = addButton(QStringLiteral("+"), QStringLiteral("Zoom in"));
    auto *rotate = addButton(QStringLiteral("Rotate"), QStringLiteral("Rotate 90\u00b0"),
                             QStringLiteral("imageRotate"));
    previousButton = addButton(QStringLiteral("\u2039"), QStringLiteral("Previous image"));
    nextButton = addButton(QStringLiteral("\u203a"), QStringLiteral("Next image"));
    compareButton = addButton(QStringLiteral("Compare"), QStringLiteral("Before/after compare"),
                              QStringLiteral("imageCompare"));
    compareButton->setCheckable(true);
    bl->addStretch(1);
    infoLabel = new QLabel(bar);
    infoLabel->setObjectName(QStringLiteral("imageInfo"));
    infoLabel->setFont(uiFont(10));
    QPalette infoPal = infoLabel->palette();
    infoPal.setColor(QPalette::WindowText, theme().textMuted);
    infoLabel->setPalette(infoPal);
    bl->addWidget(infoLabel);
    root->addWidget(bar);

    scroll = new QScrollArea(q);
    scroll->setObjectName(QStringLiteral("imageScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setAlignment(Qt::AlignCenter);
    scroll->setWidgetResizable(false);
    canvas = new Canvas(scroll);
    scroll->setWidget(canvas);
    scroll->viewport()->installEventFilter(q);
    canvas->installEventFilter(q);
    root->addWidget(scroll, 1);

    siblings = imageSiblings(path);
    siblingIndex = siblings.indexOf(QFileInfo(path).absoluteFilePath());
    if (siblingIndex < 0) siblingIndex = 0;
    previousButton->setEnabled(siblings.size() > 1);
    nextButton->setEnabled(siblings.size() > 1);
    compareButton->setEnabled(false);

    QObject::connect(fit, &QToolButton::clicked, q, [this] { setZoom(0.0); });
    QObject::connect(actual, &QToolButton::clicked, q, [this] { setZoom(1.0); });
    QObject::connect(zoomIn, &QToolButton::clicked, q,
                     [this] { setZoom(zoom >= 1.0 ? zoom * 1.25 : zoom * 1.5); });
    QObject::connect(zoomOut, &QToolButton::clicked, q,
                     [this] { setZoom(zoom > 1.0 ? zoom / 1.25 : zoom / 1.5); });
    QObject::connect(rotate, &QToolButton::clicked, q, [this] { rotateCurrent(); });
    QObject::connect(previousButton, &QToolButton::clicked, q, [this] { navigate(-1); });
    QObject::connect(nextButton, &QToolButton::clicked, q, [this] { navigate(1); });
    QObject::connect(compareButton, &QToolButton::toggled, q, [this](bool on) {
      canvas->compareOn = on;
      canvas->setCursor(on ? Qt::SplitHCursor : Qt::OpenHandCursor);
      canvas->update();
    });

    movie = new QMovie(path, QByteArray(), q);
    if (animated && movie->isValid()) {
      movie->setCacheMode(QMovie::CacheAll);
      QObject::connect(movie, &QMovie::frameChanged, q, [this] {
        if (movie && !movie->currentPixmap().isNull()) {
          canvas->movieMode = true;
          canvas->setMovieFrame(movie->currentPixmap());
          if (fitMode) fitToViewport();
        }
      });
    } else {
      movie->deleteLater();
      movie = nullptr;
    }

    setImage(image, animated);
  }

  void setImage(const QImage &image, bool animatedNow)
  {
    if (canvas->hasImage() && !image.isNull()) {
      const QImage old = canvas->sourceImage();
      if (!old.isNull() && old != image) {
        previous = old;
        hasPrevious = true;
      }
    }
    if (movie) {
      movie->stop();
      movie->deleteLater();
      movie = nullptr;
    }
    animated = animatedNow;
    canvas->movieMode = false;
    canvas->setSourceImage(image);
    if (animated) {
      movie = new QMovie(path, QByteArray(), q);
      if (movie->isValid()) {
        movie->setCacheMode(QMovie::CacheAll);
        QObject::connect(movie, &QMovie::frameChanged, q, [this] {
          if (!movie || movie->currentPixmap().isNull()) return;
          const QSize target = canvas->canvasSize();
          canvas->movieMode = true;
          canvas->setMovieFrame(movie->currentPixmap());
          if (fitMode) fitToViewport();
          else canvas->update();
          Q_UNUSED(target);
        });
        movie->start();
      } else {
        movie->deleteLater();
        movie = nullptr;
      }
    }
    canvas->previous = previous;
    compareButton->setEnabled(hasPrevious);
    compareButton->setChecked(false);
    canvas->compareOn = false;
    fitMode = true;
    fitToViewport();
    updateInfo();
  }

  void fitToViewport()
  {
    const QSize src = canvas->sourceSize();
    if (src.isEmpty()) return;
    const QSize view = scroll->viewport()->size();
    if (view.width() <= 4 || view.height() <= 4) return;
    const double fitScale = qMin(double(view.width() - 8) / src.width(),
                                 double(view.height() - 8) / src.height());
    applyZoom(qBound(0.02, fitScale, 8.0), true);
    fitMode = true;
  }

  void applyZoom(double newZoom, bool keepFit)
  {
    zoom = qBound(0.02, newZoom, 32.0);
    if (!keepFit) fitMode = false;
    canvas->scale = zoom;
    const QSize target = canvas->canvasSize();
    const QSize view = scroll->viewport()->size();
    canvas->resize(qMax(target.width(), view.width()), qMax(target.height(), view.height()));
    canvas->update();
    updateInfo();
  }

  void setZoom(double factor, const QPoint &anchorViewport = QPoint(-1, -1))
  {
    if (factor <= 0.0) {
      fitMode = true;
      fitToViewport();
      return;
    }
    fitMode = false;
    if (anchorViewport.x() < 0) {
      applyZoom(factor, false);
      return;
    }
    const QSize src = canvas->sourceSize();
    if (src.isEmpty()) {
      applyZoom(factor, false);
      return;
    }
    const int oldW = qMax(1, qRound(src.width() * zoom));
    const int oldH = qMax(1, qRound(src.height() * zoom));
    const int oldOffX = qMax(0, (canvas->width() - oldW) / 2);
    const int oldOffY = qMax(0, (canvas->height() - oldH) / 2);
    const double imgX = (scroll->horizontalScrollBar()->value() + anchorViewport.x() - oldOffX) / zoom;
    const double imgY = (scroll->verticalScrollBar()->value() + anchorViewport.y() - oldOffY) / zoom;
    applyZoom(factor, false);
    const int newW = qMax(1, qRound(src.width() * zoom));
    const int newH = qMax(1, qRound(src.height() * zoom));
    const int newOffX = qMax(0, (canvas->width() - newW) / 2);
    const int newOffY = qMax(0, (canvas->height() - newH) / 2);
    scroll->horizontalScrollBar()->setValue(qRound(imgX * zoom + newOffX - anchorViewport.x()));
    scroll->verticalScrollBar()->setValue(qRound(imgY * zoom + newOffY - anchorViewport.y()));
  }

  void rotateCurrent()
  {
    const QImage src = canvas->sourceImage();
    if (src.isNull()) return;
    const bool wasFit = fitMode;
    QTransform t;
    t.rotate(90);
    const QImage rotated = src.transformed(t);
    if (movie) movie->stop();
    canvas->movieMode = false;
    canvas->setSourceImage(rotated);
    if (wasFit) fitToViewport();
    else applyZoom(zoom, false);
    updateInfo();
  }

  void navigate(int delta)
  {
    if (siblings.size() <= 1) return;
    siblingIndex = (siblingIndex + delta + siblings.size()) % siblings.size();
    const QString next = siblings.at(siblingIndex);
    const QImage loaded = loadBoundedImage(next);
    if (loaded.isNull()) return;
    const QString old = path;
    path = next;
    setImage(loaded, QFileInfo(next).suffix().toLower() == QStringLiteral("gif"));
    Q_UNUSED(old);
  }

  void updateInfo()
  {
    const QSize src = canvas->sourceSize();
    if (src.isEmpty()) {
      infoLabel->clear();
      return;
    }
    const QFileInfo fi(path);
    infoLabel->setText(QStringLiteral("%1 \u00d7 %2 \u00b7 %3% \u00b7 %4")
                           .arg(src.width())
                           .arg(src.height())
                           .arg(qRound(zoom * 100))
                           .arg(humanFileSize(fi.size())));
  }

  ImageViewer *q = nullptr;
  QString path;
  bool animated = false;
  QVBoxLayout *root = nullptr;
  QScrollArea *scroll = nullptr;
  Canvas *canvas = nullptr;
  QLabel *infoLabel = nullptr;
  QToolButton *previousButton = nullptr;
  QToolButton *nextButton = nullptr;
  QToolButton *compareButton = nullptr;
  QMovie *movie = nullptr;
  QStringList siblings;
  int siblingIndex = 0;
  double zoom = 1.0;
  bool fitMode = true;
  bool hasPrevious = false;
  QImage previous;
};

ImageViewer::ImageViewer(const QString &path, const QImage &image, bool animated, QWidget *parent)
    : QWidget(parent), d(new Impl(this, path, image, animated))
{
  setObjectName(QStringLiteral("imageViewer"));
}

ImageViewer::~ImageViewer()
{
  if (d->movie) d->movie->stop();
  delete d;
}

void ImageViewer::setImage(const QImage &image, bool animated)
{
  d->setImage(image, animated);
}

QImage ImageViewer::currentImage() const
{
  return d->canvas->sourceImage();
}

void ImageViewer::setZoom(double factor)
{
  d->setZoom(factor);
}

double ImageViewer::zoom() const
{
  return d->zoom;
}

void ImageViewer::rotateBy(int degrees)
{
  if (degrees == 90 || degrees == -270) d->rotateCurrent();
}

bool ImageViewer::isAnimated() const
{
  return d->movie != nullptr;
}

void ImageViewer::stopPlayback()
{
  if (d->movie) d->movie->stop();
}

bool ImageViewer::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == d->scroll->viewport() && event->type() == QEvent::Resize) {
    if (d->fitMode) d->fitToViewport();
    else {
      const QSize view = d->scroll->viewport()->size();
      d->canvas->resize(qMax(d->canvas->canvasSize().width(), view.width()),
                        qMax(d->canvas->canvasSize().height(), view.height()));
    }
  }
  if (event->type() == QEvent::Wheel && watched == d->scroll->viewport()) {
    auto *we = static_cast<QWheelEvent *>(event);
    const int delta = we->angleDelta().y();
    if (delta != 0) {
      const double factor = std::pow(1.15, delta / 120.0);
      const QPoint pos = we->position().toPoint();
      d->setZoom(d->zoom * factor, pos);
      return true;
    }
  }
  if (event->type() == QEvent::KeyPress) {
    auto *ke = static_cast<QKeyEvent *>(event);
    if (ke->key() == Qt::Key_Left) { d->navigate(-1); return true; }
    if (ke->key() == Qt::Key_Right) { d->navigate(1); return true; }
  }
  return QWidget::eventFilter(watched, event);
}

} // namespace lazycoder

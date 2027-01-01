#include "ui/fileviewerparts.h"

#include "ui/filepreview.h"
#include "ui/widgets.h"

#include <QBuffer>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QSharedPointer>
#include <QSignalBlocker>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <cmath>
#include <functional>

namespace lazycoder {

namespace {

void paintSlide(QPainter &p, const SlideData &slide, double emuWidth, double emuHeight,
                const QRectF &target)
{
  const double sx = target.width() / qMax(1.0, emuWidth);
  const double sy = target.height() / qMax(1.0, emuHeight);
  p.fillRect(target, QColor(QStringLiteral("#ffffff")));
  for (const SlideShape &shape : slide.shapes) {
    QRectF r(target.left() + shape.rect.x() * sx, target.top() + shape.rect.y() * sy,
             shape.rect.width() * sx, shape.rect.height() * sy);
    if (shape.image && !shape.picture.isNull()) {
      p.drawImage(r, shape.picture);
    } else if (!shape.text.trimmed().isEmpty()) {
      p.setPen(QColor(QStringLiteral("#1d1d1f")));
      QFont f = uiFont(11);
      f.setPixelSize(qMax(7, int(r.height() / qMax(2, shape.text.count(QLatin1Char('\n')) + 2))));
      p.setFont(f);
      p.drawText(r, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, shape.text);
    }
  }
}

class SlideCanvas : public QWidget {
public:
  SlideCanvas(QSharedPointer<PresentationData> data, QWidget *parent = nullptr)
      : QWidget(parent), data_(std::move(data))
  {
    setMinimumHeight(220);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  }
  void setSlide(int index)
  {
    if (!data_ || data_->slides.isEmpty()) return;
    index_ = qBound(0, index, int(data_->slides.size()) - 1);
    update();
    emitChanged();
  }
  int slideIndex() const { return index_; }
  std::function<void(int)> onSlideChanged;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.fillRect(rect(), theme().bgBase.darker(115));
    if (!data_ || index_ < 0 || index_ >= data_->slides.size()) return;
    const double aspect = data_->emuWidth / qMax(1.0, data_->emuHeight);
    QRectF target(0, 0, width(), width() / aspect);
    if (target.height() > height()) {
      target.setHeight(height());
      target.setWidth(height() * aspect);
    }
    target.moveCenter(QRectF(rect()).center());
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(0, 0, 0, 60), 1));
    paintSlide(p, data_->slides.at(index_), data_->emuWidth, data_->emuHeight, target);
  }
  void keyPressEvent(QKeyEvent *event) override
  {
    if (event->key() == Qt::Key_Right || event->key() == Qt::Key_PageDown) {
      setSlide(index_ + 1);
      return;
    }
    if (event->key() == Qt::Key_Left || event->key() == Qt::Key_PageUp) {
      setSlide(index_ - 1);
      return;
    }
    QWidget::keyPressEvent(event);
  }
  void emitChanged()
  {
    if (onSlideChanged) onSlideChanged(index_);
  }

private:
  QSharedPointer<PresentationData> data_;
  int index_ = 0;
};

class WordBrowser : public QTextBrowser {
public:
  WordBrowser(QHash<QString, QByteArray> media, QWidget *parent = nullptr)
      : QTextBrowser(parent), media_(std::move(media))
  {
    setOpenExternalLinks(false);
    setOpenLinks(false);
    QObject::connect(this, &QTextBrowser::anchorClicked, this, [this](const QUrl &url) {
      if (url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https")
          || url.scheme() == QStringLiteral("mailto"))
        QDesktopServices::openUrl(url);
    });
  }

protected:
  QVariant loadResource(int type, const QUrl &name) override
  {
    if (type == QTextDocument::ImageResource
        && name.scheme() == QStringLiteral("lazycoder-doc-media")) {
      QString key = name.path();
      if (key.startsWith(QLatin1Char('/'))) key.remove(0, 1);
      if (const auto it = media_.constFind(key); it != media_.constEnd()) {
        QBuffer buffer;
        buffer.setData(it.value());
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer);
        const QSize size = reader.size();
        if (size.isValid() && qint64(size.width()) * size.height() > 48LL * 1000 * 1000)
          return {};
        if (size.isValid() && qMax(size.width(), size.height()) > 1400)
          reader.setScaledSize(size.scaled(1400, 1400, Qt::KeepAspectRatio));
        const QImage img = reader.read();
        if (!img.isNull()) return img;
      }
      return {};
    }
    return QTextBrowser::loadResource(type, name);
  }

private:
  QHash<QString, QByteArray> media_;
};

} // namespace

QWidget *makeWordViewer(const WordDocument &doc, QWidget *parent)
{
  auto *browser = new WordBrowser(doc.media, parent);
  browser->setObjectName(QStringLiteral("wordViewer"));
  browser->setFrameShape(QFrame::NoFrame);
  QPalette pal = browser->palette();
  pal.setColor(QPalette::Base, theme().bgBase);
  pal.setColor(QPalette::Text, theme().textPrimary);
  browser->setPalette(pal);
  browser->document()->setDefaultFont(uiFont(12));
  browser->setHtml(doc.html);
  return browser;
}

QWidget *makePresentationViewer(const PresentationData &data, QWidget *parent)
{
  auto shared = QSharedPointer<PresentationData>::create(data);
  auto *root = new QWidget(parent);
  root->setObjectName(QStringLiteral("presentationViewer"));
  auto *layout = new QHBoxLayout(root);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  auto *thumbs = new QListWidget(root);
  thumbs->setObjectName(QStringLiteral("slideThumbs"));
  thumbs->setViewMode(QListView::IconMode);
  thumbs->setFlow(QListView::TopToBottom);
  thumbs->setIconSize(QSize(132, 74));
  thumbs->setSpacing(6);
  thumbs->setFixedWidth(168);
  thumbs->setMovement(QListView::Static);
  thumbs->setResizeMode(QListView::Adjust);
  const double aspect = shared->emuWidth / qMax(1.0, shared->emuHeight);
  for (int i = 0; i < shared->slides.size(); ++i) {
    const int w = 132;
    const int h = qBound(24, int(w / aspect), 180);
    QPixmap pix(w, h);
    pix.fill(Qt::white);
    QPainter p(&pix);
    paintSlide(p, shared->slides.at(i), shared->emuWidth, shared->emuHeight, QRectF(0, 0, w, h));
    p.end();
    auto *item = new QListWidgetItem(QIcon(pix), QString::number(i + 1), thumbs);
    item->setSizeHint(QSize(150, h + 24));
  }
  layout->addWidget(thumbs);

  auto *right = new QWidget(root);
  auto *rl = new QVBoxLayout(right);
  rl->setContentsMargins(8, 8, 8, 8);
  rl->setSpacing(6);
  auto *canvas = new SlideCanvas(shared, right);
  canvas->setObjectName(QStringLiteral("slideCanvas"));
  rl->addWidget(canvas, 1);
  auto *nav = new QHBoxLayout;
  auto *prev = new QPushButton(QStringLiteral("\u2039 Previous"), right);
  auto *next = new QPushButton(QStringLiteral("Next \u203a"), right);
  auto *counter = new QLabel(right);
  nav->addWidget(prev);
  nav->addStretch(1);
  nav->addWidget(counter);
  nav->addStretch(1);
  nav->addWidget(next);
  rl->addLayout(nav);
  auto *notesTitle = new QLabel(QStringLiteral("Speaker notes"), right);
  notesTitle->setFont(uiFont(10, QFont::DemiBold));
  auto *notes = new QLabel(right);
  notes->setObjectName(QStringLiteral("slideNotes"));
  notes->setWordWrap(true);
  notes->setAlignment(Qt::AlignLeft | Qt::AlignTop);
  notes->setFont(uiFont(11));
  notes->setMinimumHeight(48);
  notes->setTextInteractionFlags(Qt::TextSelectableByMouse);
  rl->addWidget(notesTitle);
  rl->addWidget(notes);
  layout->addWidget(right, 1);

  const int slideCount = int(shared->slides.size());
  canvas->onSlideChanged = [shared, thumbs, counter, notes, prev, next, slideCount](int index) {
    if (slideCount <= 0) return;
    index = qBound(0, index, slideCount - 1);
    if (thumbs->currentRow() != index) {
      QSignalBlocker block(thumbs);
      thumbs->setCurrentRow(index);
    }
    counter->setText(QStringLiteral("%1 / %2").arg(index + 1).arg(slideCount));
    const QString n = shared->slides.at(index).notes;
    notes->setText(n.isEmpty() ? QStringLiteral("(no notes)") : n);
    prev->setEnabled(index > 0);
    next->setEnabled(index + 1 < slideCount);
  };
  QObject::connect(prev, &QPushButton::clicked, root, [canvas] {
    if (canvas->slideIndex() > 0) canvas->setSlide(canvas->slideIndex() - 1);
  });
  QObject::connect(next, &QPushButton::clicked, root, [canvas] {
    canvas->setSlide(canvas->slideIndex() + 1);
  });
  QObject::connect(thumbs, &QListWidget::currentRowChanged, root, [canvas](int row) {
    if (row >= 0) canvas->setSlide(row);
  });
  if (slideCount > 0) canvas->setSlide(0);
  return root;
}

QWidget *makeZipViewer(const QVector<ZipEntryInfo> &entries, bool truncated, QWidget *parent)
{
  auto *root = new QWidget(parent);
  root->setObjectName(QStringLiteral("zipViewer"));
  auto *layout = new QVBoxLayout(root);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  auto *tree = new QTreeWidget(root);
  tree->setObjectName(QStringLiteral("zipList"));
  tree->setColumnCount(3);
  tree->setHeaderLabels({QStringLiteral("Name"), QStringLiteral("Size"), QStringLiteral("Compressed")});
  tree->setRootIsDecorated(false);
  tree->setAlternatingRowColors(true);
  tree->setUniformRowHeights(true);
  for (const ZipEntryInfo &entry : entries) {
    auto *item = new QTreeWidgetItem(tree);
    item->setText(0, entry.name);
    item->setIcon(0, QIcon());
    item->setText(1, entry.directory ? QStringLiteral("\u2014") : humanFileSize(entry.uncompressedSize));
    item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    item->setText(2, entry.directory ? QStringLiteral("\u2014") : humanFileSize(entry.compressedSize));
    item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
  }
  tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  layout->addWidget(tree, 1);
  if (truncated) {
    auto *note = new QLabel(QStringLiteral("The archive lists more entries than shown."), root);
    note->setFont(uiFont(10));
    note->setContentsMargins(8, 4, 8, 4);
    layout->addWidget(note);
  }
  return root;
}

} // namespace lazycoder

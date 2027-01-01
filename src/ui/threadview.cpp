#include "ui/threadview.h"

#include "agent/swarm.h"
#include "agent/tools.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "ui/glisseloader.h"
#include "ui/icons.h"
#include "core/diff.h"
#include "core/memory.h"
#include "core/tokens.h"
#include "core/usagelimit.h"
#include "ui/markdown.h"
#include "ui/widgets.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QDesktopServices>
#include <QClipboard>
#include <QCoreApplication>
#include <QEventLoop>
#include <QCryptographicHash>
#include <QDir>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QAbstractTextDocumentLayout>
#include <QStandardPaths>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextEdit>
#include <QTextImageFormat>
#include <QTimer>
#include <QJsonDocument>
#include <QSyntaxHighlighter>
#include <QFontMetricsF>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QToolTip>
#include <QBuffer>
#include <QImage>
#include <QtMath>
#include <QImageReader>
#include <QVBoxLayout>

namespace lazycoder {

namespace {

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

// A row expanded by the reader must not keep the transcript pinned to the
// bottom: the range change from the growing body would otherwise scroll far
// past the row that was clicked.
void holdScrollAnchor(QWidget *from)
{
  for (QWidget *ancestor = from->parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
    if (auto *threadView = qobject_cast<ThreadView *>(ancestor)) {
      threadView->holdScrollPosition();
      return;
    }
  }
}

// Read-only markdown body that sizes itself to its document.
// Rendered-document cache for MarkdownView: re-rendering a long chat's
// markdown on every session switch cost hundreds of ms; documents are
// keyed by (text, width, theme) and refcounted by their live views.
// Eviction only drops zero-use entries (soft cap, so a visible document
// is never deleted from under its view).
struct MarkdownDocumentCache {
  struct Entry {
    QTextDocument *doc = nullptr;
    int uses = 0;
  };
  QHash<quint64, Entry> entries;
  QList<quint64> order;
};

MarkdownDocumentCache &markdownDocumentCache()
{
  static MarkdownDocumentCache cache;
  return cache;
}

void evictMarkdownDocumentCache()
{
  auto &cache = markdownDocumentCache();
  while (cache.entries.size() > 24) {
    bool evicted = false;
    for (int i = 0; i < cache.order.size(); ++i) {
      auto it = cache.entries.find(cache.order[i]);
      if (it != cache.entries.end() && it->uses == 0) {
        delete it->doc;
        cache.entries.remove(cache.order[i]);
        cache.order.removeAt(i);
        evicted = true;
        break;
      }
    }
    if (!evicted)
      break;
  }
}

class MarkdownView : public QTextEdit {
public:
  explicit MarkdownView(QWidget *parent = nullptr) : QTextEdit(parent)
  {
    setReadOnly(true);
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    document()->setDocumentMargin(backdrop::active() ? 12 : 0);
    viewport()->setAutoFillBackground(false);
    setMouseTracking(true);
    viewport()->setMouseTracking(true);
    QPalette palette = this->palette();
    palette.setColor(QPalette::Base, Qt::transparent);
    palette.setColor(QPalette::Text, theme().textPrimary);
    setPalette(palette);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
      const qreal targetMargin = backdrop::active() ? 12 : 0;
      if (document()->documentMargin() != targetMargin) {
        document()->setDocumentMargin(targetMargin);
        syncHeight();
      }
      if (!text_.isEmpty()) setMarkdown(text_);
    });
    connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this, [this](const QSizeF &) { syncHeight(); });
    // Trailing debounce for resize-driven re-renders: a window drag fires
    // dozens of resize events, each previously re-rendering every message.
    resizeTimer_.setSingleShot(true);
    resizeTimer_.setInterval(100);
    connect(&resizeTimer_, &QTimer::timeout, this, [this] {
      if (!text_.isEmpty()) renderMarkdown();
    });
  }

  ~MarkdownView() override { releaseCachedDocument(); }

  QString text() const { return text_; }

  void setMarkdown(const QString &text)
  {
    // Streaming fast path: when the new text strictly extends what is
    // already rendered, append the suffix instead of a full re-render
    // (which made long streams O(n^2)). Formatting inside the appended
    // suffix is transiently plain; finalizeStreaming() forces the exact
    // full render when the stream ends.
    const bool incremental = cachedDoc_ == nullptr && !text_.isEmpty()
        && text.size() > text_.size() && text.startsWith(text_);
    const QString suffix = incremental ? text.mid(text_.size()) : QString();
    text_ = text;
    renderedWidth_ = viewport()->width();
    // Plain appends cannot format a fenced code block (header, background,
    // per-line blocks), so once a fence appears the stream renders in full
    // until it settles instead of snapping into shape only at finalize.
    if (incremental && !hasFence_ && !containsFenceLine(suffix) && appendSuffix(suffix)) {
      syncHeight();
      return;
    }
    renderMarkdown();
  }

  // Force the exact full render (stream finished / text settled).
  void finalizeStreaming()
  {
    if (!text_.isEmpty()) renderMarkdown();
  }

protected:
  void paintEvent(QPaintEvent *event) override
  {
    if (backdrop::active()) {
      QPainter bg(viewport());
      backdrop::paintGlass(viewport(), bg, QRectF(viewport()->rect()), 8, backdrop::TintCard);
    }
    QTextEdit::paintEvent(event);
  }

  void resizeEvent(QResizeEvent *event) override
  {
    QTextEdit::resizeEvent(event);
    // Fenced code headers place Copy with a right tab, so re-render when the
    // content width changes (debounced: coalesces a whole resize drag).
    if (!text_.isEmpty() && qAbs(renderedWidth_ - viewport()->width()) > 16) {
      const int w = viewport()->width();
      const bool firstLayout = renderedWidth_ < 120;
      renderedWidth_ = w;
      if (firstLayout && w >= 120) {
        // Widget was rendered while hidden at a tiny fallback width; render
        // now at the real width instead of keeping the inflated height for
        // the debounce interval (which leaves a blank bottom gap).
        resizeTimer_.stop();
        renderMarkdown();
      } else {
        resizeTimer_.start();
      }
    }
    syncHeight();
  }

  void showEvent(QShowEvent *event) override
  {
    QTextEdit::showEvent(event);
    if (!text_.isEmpty() && renderedWidth_ == 0) {
      QTimer::singleShot(0, this, [this] {
        if (!text_.isEmpty() && renderedWidth_ == 0) renderMarkdown();
      });
    }
  }

  void hideEvent(QHideEvent *event) override
  {
    resizeTimer_.stop();
    QTextEdit::hideEvent(event);
  }

  void mouseMoveEvent(QMouseEvent *event) override
  {
    const QTextBlock block = cursorForPosition(event->pos()).block();
    const bool overCopy = block.blockFormat().hasProperty(CodeBlockProperty);
    const bool overLink = !anchorAt(event->pos()).isEmpty();
    if (overCopy || overLink) {
      viewport()->setCursor(Qt::PointingHandCursor);
      return;
    }
    viewport()->setCursor(Qt::IBeamCursor);
    QTextEdit::mouseMoveEvent(event);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    const QTextBlock block = cursorForPosition(event->pos()).block();
    const QTextBlockFormat format = block.blockFormat();
    if (format.hasProperty(CodeBlockProperty)) {
      QGuiApplication::clipboard()->setText(format.stringProperty(CodeBlockProperty));
      QToolTip::showText(event->globalPosition().toPoint(), QStringLiteral("Copied"), this);
      return;
    }
    const QString href = anchorAt(event->pos());
    if (!href.isEmpty()) {
      openHref(href);
      return;
    }
    // Inline images are not anchors: resolve the image char under the cursor.
    const QTextCursor cursor = cursorForPosition(event->pos());
    for (const int position : {cursor.position(), cursor.position() + 1}) {
      QTextCursor probe = cursor;
      probe.setPosition(position);
      const QTextImageFormat image = probe.charFormat().toImageFormat();
      if (image.isValid() && !image.name().isEmpty()) {
        openTarget(image.name());
        return;
      }
    }
    QTextEdit::mousePressEvent(event);
  }

private:
  // Route local files and images to the thread's file opener (the app's
  // viewer); web links keep going to the system browser.
  void openHref(const QString &href)
  {
    if (href.startsWith(QLatin1Char('#'))) return;
    const QUrl url(href);
    if (url.scheme().isEmpty() || url.scheme() == QStringLiteral("file")) {
      QString path = url.scheme() == QStringLiteral("file") ? url.toLocalFile() : href;
      // "src/foo.cpp:12", "src/foo.cpp:12:4" and "src/foo.cpp#L12" name a line
      // in the file, not a file called "foo.cpp:12".
      static const QRegularExpression lineSuffix(QStringLiteral("(?::\\d+(?::\\d+)?|#L\\d+)$"));
      path.remove(lineSuffix);
      if (openTarget(path)) return;
    }
    QDesktopServices::openUrl(url);
  }

  bool openTarget(const QString &path)
  {
    if (path.isEmpty()) return false;
    if (path.startsWith(QStringLiteral("http://")) || path.startsWith(QStringLiteral("https://"))
        || path.startsWith(QStringLiteral("mailto:"))) {
      QDesktopServices::openUrl(QUrl(path));
      return true;
    }
    for (QWidget *ancestor = parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
      if (auto *threadView = qobject_cast<ThreadView *>(ancestor)) {
        emit threadView->fileOpenRequested(path);
        return true;
      }
    }
    return false;
  }
  bool appendSuffix(const QString &suffix)
  {
    QTextDocument *doc = document();
    if (!doc || doc->isEmpty()) return false;
    QTextCursor cursor(doc);
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(suffix);
    return true;
  }

  void releaseCachedDocument()
  {
    if (!cachedDoc_)
      return;
    // Detach first: a dying view must not own (and delete) the shared doc.
    if (document() == cachedDoc_)
      setDocument(new QTextDocument(this));
    auto &cache = markdownDocumentCache();
    if (auto it = cache.entries.find(cachedKey_); it != cache.entries.end())
      --it->uses;
    cachedDoc_ = nullptr;
    cachedKey_ = 0;
  }

  static bool containsFenceLine(const QString &text)
  {
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
      const QString trimmed = line.trimmed();
      if (trimmed.startsWith(QStringLiteral("```")) || trimmed.startsWith(QStringLiteral("~~~")))
        return true;
    }
    return false;
  }

  void renderMarkdown()
  {
    // Widgets are constructed before the message column has a real width
    // (QTextEdit's fallback viewport is ~98px). Rendering there is thrown
    // away when the layout assigns the real width and re-renders every
    // message: on a 500-message thread that doubled startup work. Defer
    // until the first real layout pass instead.
    if (!isVisible() && viewport()->width() < 120) {
      renderedWidth_ = 0;
      return;
    }
    hasFence_ = containsFenceLine(text_);
    const int w = qMax(80, viewport()->width());
    const bool frostedBox = backdrop::active();
    const bool cacheable = text_.size() > 512;
    quint64 key = 0;
    if (cacheable) {
      key = qHash(text_) ^ (quint64(uint(w)) << 1) ^ qHash(theme().name)
          ^ (frostedBox ? quint64(0x9e3779b9) : quint64(0));
      auto &cache = markdownDocumentCache();
      if (auto it = cache.entries.find(key); it != cache.entries.end()) {
        if (cachedDoc_ != it->doc) {
          releaseCachedDocument();
          cachedDoc_ = it->doc;
          cachedKey_ = key;
          ++it->uses;
          setDocument(it->doc);
        }
        syncHeight();
        return;
      }
    }
    const bool hadShared = cachedDoc_ != nullptr;
    releaseCachedDocument();
    // Stop admitting new documents once the cache is over budget: live
    // views hold uses>=1 entries the soft eviction cannot drop, so the
    // entry cap is what actually bounds growth. Over-budget renders use
    // a view-owned document instead.
    const bool startCaching = cacheable && markdownDocumentCache().entries.size() < 64;
    QTextDocument *doc = document();
    if (startCaching) {
      static QObject cacheOwner;
      doc = new QTextDocument(&cacheOwner);
    } else if (cacheable || hadShared) {
      doc = new QTextDocument(this);
    }
    doc->setTextWidth(frostedBox ? qMax(80, w - 24) : w);
    MarkdownRenderer renderer(theme());
    renderer.render(doc, text_);
    doc->setDocumentMargin(frostedBox ? 12 : 0);
    doc->setTextWidth(w);
    if (cacheable) {
      setDocument(doc);
      if (startCaching) {
        auto &cache = markdownDocumentCache();
        cache.entries.insert(key, {doc, 1});
        cache.order.append(key);
        cachedDoc_ = doc;
        cachedKey_ = key;
        evictMarkdownDocumentCache();
      }
    }
    syncHeight();
  }

  void syncHeight()
  {
    const int height = int(document()->size().height()) + 2;
    if (height != minimumHeight()) setFixedHeight(height);
  }
  QString text_;
  bool hasFence_ = false;
  int renderedWidth_ = 0;
  QTextDocument *cachedDoc_ = nullptr;
  quint64 cachedKey_ = 0;
  QTimer resizeTimer_;
};

// styles.css .compaction-card: border-tertiary, radius 8, bg-subtle,
// padding 8px 10px; head row with refresh icon chip, title and right meta.
class CompactionCard : public QWidget {
public:
  CompactionCard(const Message &message, std::function<void()> onUndo = {},
                 QWidget *parent = nullptr)
      : QWidget(parent)
  {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(0);

    const QJsonObject meta = message.extra.value(QStringLiteral("compaction")).toObject();
    const bool automatic = meta.value(QStringLiteral("automatic")).toBool(false);
    const int removed = int(meta.value(QStringLiteral("removed")).toDouble(0));
    const bool summarized = meta.value(QStringLiteral("summarized")).toBool(false);

    auto *head = new QWidget(this);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(0, 0, 0, 0);
    headLayout->setSpacing(7);
    headLayout->addWidget(new IconChip(QStringLiteral("refresh"), ChipTone::Warning, 22, head));
    auto *title = new QLabel(automatic ? QStringLiteral("Context compacted automatically")
                                       : QStringLiteral("Context compacted"), head);
    title->setFont(uiFont(11, QFont::DemiBold));
    QPalette titlePalette;
    titlePalette.setColor(QPalette::WindowText, theme().textPrimary);
    title->setPalette(titlePalette);
    headLayout->addWidget(title);
    const int tokensBefore = int(meta.value(QStringLiteral("tokensBefore")).toDouble(0));
    const int tokensAfter = int(meta.value(QStringLiteral("tokensAfter")).toDouble(0));
    QString metaText = (removed > 0 ? QStringLiteral("%1 earlier messages").arg(removed)
                                    : QStringLiteral("Earlier messages"))
        + (summarized ? QStringLiteral(" summarized") : QStringLiteral(" removed"));
    if (tokensBefore > 0 || tokensAfter > 0)
      metaText += QStringLiteral(" · %1 → %2 tokens")
                      .arg(formatTokens(tokensBefore), formatTokens(tokensAfter));
    auto *metaLabel = new QLabel(metaText, head);
    metaLabel->setObjectName(QStringLiteral("compactionMeta"));
    metaLabel->setFont(uiFont(10));
    QPalette metaPalette;
    metaPalette.setColor(QPalette::WindowText, theme().textMuted);
    metaLabel->setPalette(metaPalette);
    headLayout->addWidget(metaLabel, 0, Qt::AlignRight);
    if (!meta.value(QStringLiteral("archiveFile")).toString().isEmpty() && onUndo) {
      auto *undo = new QPushButton(QStringLiteral("Undo"), head);
      undo->setObjectName(QStringLiteral("compactionUndoButton"));
      undo->setCursor(Qt::PointingHandCursor);
      undo->setFont(uiFont(10, QFont::DemiBold));
      QObject::connect(undo, &QPushButton::clicked, this, [onUndo] { if (onUndo) onUndo(); });
      headLayout->addWidget(undo, 0, Qt::AlignRight);
    }
    headLayout->addStretch(1);
    layout->addWidget(head);

    static const QRegularExpression headerLine(QStringLiteral("^\\[Conversation compacted[^\\]]*\\]\\s*"));
    QString bodyHolder = message.content;
    const QString bodyText = bodyHolder.replace(headerLine, QString()).trimmed();
    if (!bodyText.isEmpty()) {
      auto *toggle = new QLabel(QStringLiteral("Summary"), this);
      toggle->setFont(uiFont(10, QFont::DemiBold));
      toggle->setCursor(Qt::PointingHandCursor);
      QPalette togglePalette;
      togglePalette.setColor(QPalette::WindowText, theme().textTertiary);
      toggle->setPalette(togglePalette);
      auto *body = new MarkdownView(this);
      body->setMarkdown(bodyText);
      connect(toggle, &QLabel::destroyed, this, [this, body] { Q_UNUSED(body); });
      // Toggle on click via a small event filter target (the label itself).
      toggle->installEventFilter(this);
      toggle->setProperty("compactionBody", QVariant::fromValue<QWidget *>(body));
      layout->addWidget(toggle);
      layout->addWidget(body);
      body->hide();
    } else {
      auto *empty = new QLabel(QStringLiteral("Earlier messages were removed to free context."), this);
      empty->setFont(uiFont(11));
      QPalette emptyPalette;
      emptyPalette.setColor(QPalette::WindowText, theme().textTertiary);
      empty->setPalette(emptyPalette);
      layout->addWidget(empty);
    }
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (event->type() == QEvent::MouseButtonPress && watched->property("compactionBody").isValid()) {
      if (auto *body = watched->property("compactionBody").value<QWidget *>()) body->setVisible(!body->isVisible());
      return true;
    }
    return QWidget::eventFilter(watched, event);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, painter, bounds, 8, backdrop::Level::Card)) {
      painter.setPen(QPen(theme().borderTertiary, 1));
      painter.setBrush(theme().bgSubtle);
      painter.drawRoundedRect(bounds, 8, 8);
    }
  }
};

// ------------------------------------------------------------ parts model
// thread.js messageBlocks / thinkingSteps derivations over Message.parts.

struct MsgPart {
  QString type; // text | reasoning | retry | tool
  QString text;
  QString id;
  int attempt = 1;
  QString message;
  qint64 delayMs = 0;
};

QVector<MsgPart> parseMsgParts(const QJsonArray &parts)
{
  QVector<MsgPart> out;
  for (const QJsonValue &value : parts) {
    const QJsonObject obj = value.toObject();
    MsgPart part;
    part.type = obj.value(QStringLiteral("type")).toString();
    part.text = obj.value(QStringLiteral("text")).toString();
    part.id = obj.value(QStringLiteral("id")).toString();
    part.attempt = qMax(1, int(obj.value(QStringLiteral("attempt")).toDouble(1)));
    part.message = obj.value(QStringLiteral("message")).toString();
    part.delayMs = qint64(obj.value(QStringLiteral("delayMs")).toDouble(0));
    out.append(part);
  }
  return out;
}

int trailingTextStart(const QVector<MsgPart> &parts)
{
  int lastActivity = -1;
  for (int i = 0; i < parts.size(); ++i) {
    if (parts[i].type != QStringLiteral("text")) lastActivity = i;
  }
  return lastActivity + 1;
}

QString trailingTextOf(const QVector<MsgPart> &parts)
{
  QString out;
  for (int i = trailingTextStart(parts); i < parts.size(); ++i) {
    if (parts[i].type == QStringLiteral("text")) out += parts[i].text;
  }
  return out;
}

struct MsgStep {
  QString kind; // reasoning | note | tool | retry
  QString key;
  QString text;
  ToolCall tool;
  bool hasTool = false;
  int attempt = 1;
  QString message;
  qint64 delayMs = 0;
};

QVector<MsgStep> thinkingStepsOf(const QVector<MsgPart> &parts,
                                 const QHash<QString, ToolCall> &toolsById)
{
  const int tailStart = trailingTextStart(parts);
  QVector<MsgStep> steps;
  QString reasoning;
  QString note;
  int reasoningIndex = 0;
  int noteIndex = 0;
  int retryIndex = 0;
  QSet<QString> seenToolIds; // one row per call even if the part was replayed
  const auto flushReasoning = [&](bool streaming) {
    if (reasoning.trimmed().isEmpty()) { reasoning.clear(); return; }
    MsgStep step;
    step.kind = QStringLiteral("reasoning");
    step.key = QStringLiteral("reason:") + QString::number(reasoningIndex++);
    step.text = reasoning;
    Q_UNUSED(streaming);
    steps.append(step);
    reasoning.clear();
  };
  const auto flushNote = [&]() {
    if (note.trimmed().isEmpty()) { note.clear(); return; }
    MsgStep step;
    step.kind = QStringLiteral("note");
    step.key = QStringLiteral("note:") + QString::number(noteIndex++);
    step.text = note;
    steps.append(step);
    note.clear();
  };
  for (int i = 0; i < parts.size(); ++i) {
    const MsgPart &part = parts[i];
    if (part.type == QStringLiteral("reasoning")) {
      flushNote();
      reasoning += part.text;
      continue;
    }
    if (part.type == QStringLiteral("text") && i < tailStart) {
      flushReasoning(false);
      note += part.text;
      continue;
    }
    flushReasoning(false);
    flushNote();
    if (part.type == QStringLiteral("tool")) {
      if (seenToolIds.contains(part.id)) continue;
      seenToolIds.insert(part.id);
      const auto it = toolsById.constFind(part.id);
      if (it == toolsById.constEnd()) continue;
      MsgStep step;
      step.kind = QStringLiteral("tool");
      step.key = QStringLiteral("tool:") + QString::number(steps.size());
      step.tool = it.value();
      step.hasTool = true;
      steps.append(step);
    } else if (part.type == QStringLiteral("retry")) {
      MsgStep step;
      step.kind = QStringLiteral("retry");
      step.key = QStringLiteral("retry:") + QString::number(retryIndex++);
      step.attempt = part.attempt;
      step.message = part.message;
      step.delayMs = part.delayMs;
      steps.append(step);
    }
  }
  flushReasoning(true);
  return steps;
}

QVector<ThinkingPart> toThinkingParts(const QVector<MsgStep> &steps)
{
  QVector<ThinkingPart> out;
  for (const MsgStep &step : steps) {
    ThinkingPart part;
    if (step.kind == QStringLiteral("reasoning")) {
      part.kind = ThinkingPart::Reasoning;
      part.text = step.text;
    } else if (step.kind == QStringLiteral("note")) {
      part.kind = ThinkingPart::Note;
      part.text = step.text;
    } else if (step.kind == QStringLiteral("retry")) {
      part.kind = ThinkingPart::Retry;
      part.attempt = step.attempt;
      part.message = step.message;
      part.delayMs = step.delayMs;
    } else {
      part.kind = ThinkingPart::Tool;
      part.toolId = step.tool.id;
    }
    out.append(part);
  }
  return out;
}

struct MsgBlock {
  QString type; // text | reasoning | retry | tools
  QString text;
  QVector<ToolCall> tools;
  int attempt = 1;
  QString message;
  qint64 delayMs = 0;
};

// thread.js messageBlocks: ordered blocks, with the legacy fallback.
QVector<MsgBlock> messageBlocksOf(const Message &message)
{
  QHash<QString, ToolCall> toolsById;
  for (const ToolCall &tool : message.toolCalls) toolsById.insert(tool.id, tool);

  QVector<MsgBlock> blocks;
  const auto pushTool = [&blocks](const ToolCall &tool) {
    if (!blocks.isEmpty() && blocks.last().type == QStringLiteral("tools")) {
      blocks.last().tools.append(tool);
    } else {
      MsgBlock block;
      block.type = QStringLiteral("tools");
      block.tools.append(tool);
      blocks.append(block);
    }
  };

  if (!message.parts.isEmpty()) {
    QSet<QString> seenToolIds; // a replayed tool part must not duplicate its row
    for (const MsgPart &part : parseMsgParts(message.parts)) {
      if (part.type == QStringLiteral("text")) {
        if (!blocks.isEmpty() && blocks.last().type == QStringLiteral("text")) blocks.last().text += part.text;
        else {
          MsgBlock block;
          block.type = QStringLiteral("text");
          block.text = part.text;
          blocks.append(block);
        }
      } else if (part.type == QStringLiteral("reasoning")) {
        if (!blocks.isEmpty() && blocks.last().type == QStringLiteral("reasoning")) blocks.last().text += part.text;
        else {
          MsgBlock block;
          block.type = QStringLiteral("reasoning");
          block.text = part.text;
          blocks.append(block);
        }
      } else if (part.type == QStringLiteral("retry")) {
        MsgBlock block;
        block.type = QStringLiteral("retry");
        block.attempt = part.attempt;
        block.message = part.message;
        block.delayMs = part.delayMs;
        blocks.append(block);
      } else if (part.type == QStringLiteral("tool")) {
        if (seenToolIds.contains(part.id)) continue;
        seenToolIds.insert(part.id);
        const auto it = toolsById.constFind(part.id);
        ToolCall tool = it != toolsById.constEnd() ? it.value() : ToolCall();
        if (it == toolsById.constEnd()) {
          tool.id = part.id;
          tool.name = QStringLiteral("tool");
          tool.status = QStringLiteral("done");
        }
        pushTool(tool);
      }
    }
  } else {
    if (!message.reasoning.isEmpty()) {
      MsgBlock block;
      block.type = QStringLiteral("reasoning");
      block.text = message.reasoning;
      blocks.append(block);
    }
    if (!message.content.isEmpty()) {
      MsgBlock block;
      block.type = QStringLiteral("text");
      block.text = message.content;
      blocks.append(block);
    }
    for (const ToolCall &tool : message.toolCalls) pushTool(tool);
  }

  QVector<MsgBlock> filtered;
  for (const MsgBlock &block : blocks) {
    if (block.type != QStringLiteral("text") || !block.text.trimmed().isEmpty()) filtered.append(block);
  }
  return filtered;
}

QString formatDurationMs(qint64 ms)
{
  const qint64 value = qMax<qint64>(0, ms);
  if (value < 1000) return QStringLiteral("%1 ms").arg(value);
  const double seconds = value / 1000.0;
  if (seconds < 60) return QStringLiteral("%1 s").arg(seconds, 0, 'f', 1);
  const qint64 whole = qint64(std::round(seconds));
  return QStringLiteral("%1m %2s").arg(whole / 60).arg(whole % 60);
}

QLabel *makeTextLabel(const QString &text, double size, const QColor &color, QWidget *parent,
                      QFont::Weight weight = QFont::Normal)
{
  auto *label = new QLabel(text, parent);
  label->setFont(uiFont(size, weight));
  QPalette palette;
  palette.setColor(QPalette::WindowText, color);
  // Labels nested in buttons (diff summary row) draw with the Text role
  // inherited from the button palette - set both so they match everywhere.
  palette.setColor(QPalette::Text, color);
  palette.setColor(QPalette::ButtonText, color);
  label->setPalette(palette);
  return label;
}


// .msg-action: icon + label text button (Copy / Retry).
class TextActionButton : public QAbstractButton {
public:
  TextActionButton(const QString &iconName, const QString &text, QWidget *parent = nullptr)
      : QAbstractButton(parent), iconName_(iconName), text_(text)
  {
    setCursor(Qt::PointingHandCursor);
    setFixedHeight(24);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

  void setLabel(const QString &text)
  {
    text_ = text;
    update();
    updateGeometry();
  }

  QSize sizeHint() const override
  {
    return QSize(QFontMetrics(uiFont(10)).horizontalAdvance(text_) + 30, 24);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (underMouse()) {
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 5,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgHover);
        painter.drawRoundedRect(rect(), 5, 5);
      }
    }
    paintIcon(painter, iconName_, QRectF(6, 6.5, 11, 11),
              underMouse() ? t.textPrimary : t.textTertiary, 1.6);
    painter.setFont(uiFont(10));
    painter.setPen(underMouse() ? t.textPrimary : t.textTertiary);
    painter.drawText(QRectF(21, 0, width() - 24, height()), Qt::AlignLeft | Qt::AlignVCenter, text_);
  }

private:
  QString iconName_;
  QString text_;
};

// .continue-btn (primary-soft/accent) and .pill-btn (bordered quiet) buttons.
class MiniPillButton : public QAbstractButton {
public:
  enum Style { Continue, Pill };
  MiniPillButton(Style style, const QString &text, QWidget *parent = nullptr)
      : QAbstractButton(parent), style_(style), text_(text)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

  QSize sizeHint() const override
  {
    const int h = style_ == Continue ? 30 : 26;
    const int pad = style_ == Continue ? 30 : 20;
    const double size = style_ == Continue ? 12.5 : 11.5;
    const int weight = style_ == Continue ? QFont::DemiBold : QFont::Medium;
    return QSize(QFontMetrics(uiFont(size, weight)).horizontalAdvance(text_) + pad, h);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF pillBounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (style_ == Continue) {
      if (!backdrop::surface(this, painter, pillBounds, 9, backdrop::Level::Control)) {
        painter.setPen(QPen(t.alpha(t.primary, 0.35), 1));
        painter.setBrush(underMouse() ? t.alpha(t.primary, 0.26) : t.primarySoft);
        painter.drawRoundedRect(pillBounds, 9, 9);
      }
      painter.setPen(underMouse() ? t.textPrimary : t.accent);
    } else {
      if (!backdrop::surface(this, painter, pillBounds, 8, backdrop::Level::Control)) {
        painter.setPen(QPen(t.border, 1));
        painter.setBrush(underMouse() ? (t.dark ? t.fillSecondary : t.bgActive)
                                      : (t.dark ? t.alpha(t.fillSecondary, 0.35) : t.alpha(t.bgMuted, 0.75)));
        painter.drawRoundedRect(pillBounds, 8, 8);
      }
      painter.setPen(underMouse() ? t.textPrimary : t.textSecondary);
    }
    painter.setFont(uiFont(style_ == Continue ? 12.5 : 11.5,
                           style_ == Continue ? QFont::DemiBold : QFont::Medium));
    painter.drawText(rect(), Qt::AlignCenter, text_);
  }

private:
  Style style_;
  QString text_;
};

// Rounded chip background (.tool-kind, .changes-glyph, .change-badge).
class ChipBox : public QWidget {
public:
  ChipBox(const QColor &bg, int radius, QWidget *parent = nullptr) : QWidget(parent), radius_(radius)
  {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    bg_ = bg;
    repaintOnThemeChange(this);
  }
  void setBackground(const QColor &bg)
  {
    bg_ = bg;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5),
                           radius_, backdrop::Level::Control)) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(bg_);
      painter.drawRoundedRect(rect(), radius_, radius_);
    }
  }

private:
  QColor bg_;
  int radius_ = 5;
};

// Decode at (near) display size instead of full resolution when building
// bubble thumbnails (see composer.cpp for rationale).
QImage loadImageScaledFromData(const QByteArray &data, int maxDim)
{
  QBuffer buffer;
  buffer.setData(data);
  if (!buffer.open(QIODevice::ReadOnly)) return {};
  QImageReader reader(&buffer);
  const QSize size = reader.size();
  if (size.isValid() && maxDim > 0) {
    const qint64 pixels = qint64(size.width()) * qint64(size.height());
    const qint64 maxPixels = memory::maxDecodePixels();
    if (size.width() > maxDim || size.height() > maxDim || pixels > maxPixels) {
      QSize target = size.scaled(maxDim, maxDim, Qt::KeepAspectRatio);
      if (pixels > maxPixels) {
        const qreal factor = qSqrt(qreal(maxPixels) / qreal(pixels));
        const QSize pixelTarget(qMax(1, int(size.width() * factor)),
                                qMax(1, int(size.height() * factor)));
        if (qint64(pixelTarget.width()) * pixelTarget.height()
            < qint64(target.width()) * target.height())
          target = pixelTarget;
      }
      if (target.isValid() && target != size) reader.setScaledSize(target);
    }
  }
  return reader.read();
}

// Rounded-corner pixmap with a hairline border (sent-message image thumbs).
QPixmap roundedPixmap(const QPixmap &source, int radius)
{
  QPixmap out(source.size());
  out.fill(Qt::transparent);
  QPainter painter(&out);
  painter.setRenderHint(QPainter::Antialiasing, true);
  QPainterPath clip;
  clip.addRoundedRect(QRectF(0.5, 0.5, source.width() - 1, source.height() - 1), radius, radius);
  painter.setClipPath(clip);
  painter.drawPixmap(0, 0, source);
  painter.setClipPath(clip);
  painter.setPen(QPen(theme().border, 1));
  painter.setBrush(Qt::NoBrush);
  painter.drawRoundedRect(QRectF(0.5, 0.5, source.width() - 1, source.height() - 1), radius, radius);
  return out;
}

// Small tinted pill for +N / -N diff stats ("stat chips" in the changes
// card head, file rows and diff summary rows).
QWidget *makeStatChip(const QString &text, const QColor &fg, const QColor &bg, QWidget *parent)
{
  const Theme &t = theme();
  auto *chip = new ChipBox(bg, 5, parent);
  auto *layout = new QHBoxLayout(chip);
  layout->setContentsMargins(6, 2, 6, 2);
  layout->setSpacing(0);
  auto *label = makeTextLabel(text, 10.5, fg, chip, QFont::DemiBold);
  QFont font = codeFont(10.5);
  font.setWeight(QFont::DemiBold);
  label->setFont(font);
  layout->addWidget(label);
  Q_UNUSED(t);
  return chip;
}

// T3 error row (TimelineWorkEntryRow error case): circle-alert icon plus
// medium destructive label inline - no filled banner behind it.
class ErrorCardFinal : public QWidget {
public:
  ErrorCardFinal(const QString &error, QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(9);
    layout->addWidget(new IconChip(QStringLiteral("circle-alert"), ChipTone::Danger, 24, this),
                      0, Qt::AlignTop);
    auto *label = makeTextLabel(error, 13, theme().textPrimary, this, QFont::Medium);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(label, 1);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, painter, bounds, 9, backdrop::Level::Card)) {
      painter.setPen(QPen(t.alpha(t.danger, 0.40), 1));
      painter.setBrush(t.alpha(t.danger, 0.10));
      painter.drawRoundedRect(bounds, 9, 9);
    } else {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.alpha(t.danger, 0.10));
      painter.drawRoundedRect(bounds, 9, 9);
    }
  }
};

// styles.css .usage-pill: 21px pill, brackets glyph, tabular numbers.
class UsagePillButton : public QAbstractButton {
public:
  UsagePillButton(qint64 totalTokens, double tokensPerSecond, QWidget *parent = nullptr)
      : QAbstractButton(parent), total_(totalTokens), speed_(tokensPerSecond)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setToolTip(QStringLiteral("Token usage for this turn"));
    repaintOnThemeChange(this);
  }

  QSize sizeHint() const override
  {
    const QFontMetrics metrics(uiFont(11, QFont::Medium));
    int w = metrics.horizontalAdvance(QStringLiteral("%1 tokens").arg(formatTokens(total_))) + 36;
    if (speed_ > 0) w += metrics.horizontalAdvance(QStringLiteral(" %1 tok/s").arg(speed_, 0, 'f', 1)) + 4;
    return QSize(w, 24);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (backdrop::active()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor(255, 255, 255, underMouse() ? 22 : 14));
      painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    } else {
      painter.setPen(QPen(underMouse() ? t.border : t.borderTertiary, 1));
      painter.setBrush(underMouse() ? t.bgHover : (t.dark ? t.alpha(t.fillSecondary, 0.55) : t.alpha(t.bgMuted, 0.85)));
      painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }
    paintIcon(painter, QStringLiteral("brackets"), QRectF(9, 6.5, 11, 11), t.textTertiary, 1.5);
    painter.setFont(uiFont(11, QFont::Medium));
    painter.setPen(underMouse() ? t.textPrimary : t.textSecondary);
    const QString text = QStringLiteral("%1 tokens").arg(formatTokens(total_))
        + (speed_ > 0 ? QStringLiteral("  %1 tok/s").arg(speed_, 0, 'f', 1) : QString());
    painter.drawText(QRectF(25, 0, width() - 28, height()), Qt::AlignLeft | Qt::AlignVCenter, text);
  }

private:
  qint64 total_ = 0;
  double speed_ = 0;
};

// Painted card for the usage popover. The popup window is translucent
// (rounded corners), so the card fill/border/shadow must be painted here -
// without it the labels float transparently over the thread.
class UsageCard : public QWidget {
public:
  explicit UsageCard(QWidget *parent = nullptr)
      : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint)
  {
    setAutoFillBackground(false);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -6.5);
    if (!backdrop::surface(this, painter, bounds, 10, backdrop::Level::Popup)) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor(0, 0, 0, 55));
      painter.drawRoundedRect(QRectF(3, 5, width() - 6, height() - 8), 12, 12);
      painter.setPen(QPen(t.border, 1));
      painter.setBrush(t.bgElevated);
      painter.drawRoundedRect(bounds, 12, 12);
    }
  }
};

// thread.js renderUsagePill popover: "Turn usage" detail rows.
void showUsagePopover(QWidget *anchor, const QJsonObject &usage, const QJsonObject &timing,
                      const QString &model)
{
  auto *pop = new UsageCard(nullptr);
  pop->setAttribute(Qt::WA_DeleteOnClose);
  pop->setAttribute(Qt::WA_TranslucentBackground);
  auto *layout = new QVBoxLayout(pop);
  // Padding accounts for the painted shadow offset (card inset above).
  layout->setContentsMargins(10, 9, 10, 15);
  layout->setSpacing(0);
  auto *title = makeTextLabel(QStringLiteral("TURN USAGE"), 9.5, theme().textTertiary, pop, QFont::DemiBold);
  auto *titleHost = new QWidget(pop);
  auto *titleLayout = new QHBoxLayout(titleHost);
  titleLayout->setContentsMargins(9, 0, 9, 0);
  titleLayout->addWidget(title);
  layout->addWidget(titleHost);

  // Clamp in the double domain before casting (persisted usage is external
  // JSON; 1e30 → qint64 is UB).
  const auto clampedCount = [](const QJsonValue &value) {
    return qint64(qBound(0.0, value.toDouble(), 9e15));
  };
  const qint64 totalField = clampedCount(usage.value(QStringLiteral("totalTokens")));
  const qint64 total = totalField > 0
      ? totalField
      : clampedCount(usage.value(QStringLiteral("inputTokens")))
            + clampedCount(usage.value(QStringLiteral("outputTokens")));
  struct Row { QString label; QString value; };
  QVector<Row> rows;
  if (!model.trimmed().isEmpty()) rows.append({QStringLiteral("Model"), model.trimmed()});
  const auto addCount = [&rows, &clampedCount](const QString &label, const QJsonValue &value) {
    const qint64 n = clampedCount(value);
    if (n > 0) rows.append({label, formatExactTokens(n)});
  };
  addCount(QStringLiteral("Input"), usage.value(QStringLiteral("inputTokens")));
  addCount(QStringLiteral("Cache read"), usage.value(QStringLiteral("cacheReadTokens")));
  addCount(QStringLiteral("Cache write"), usage.value(QStringLiteral("cacheWriteTokens")));
  addCount(QStringLiteral("Output"), usage.value(QStringLiteral("outputTokens")));
  addCount(QStringLiteral("Reasoning"), usage.value(QStringLiteral("reasoningTokens")));
  rows.append({QStringLiteral("Total"), formatExactTokens(total)});
  rows.append({QStringLiteral("Cost"),
               usage.contains(QStringLiteral("costUsd"))
                   ? formatUsd(usage.value(QStringLiteral("costUsd")).toDouble())
                   : QStringLiteral("\u2014")});
  if (!timing.isEmpty()) {
    if (timing.contains(QStringLiteral("durationMs"))) {
      rows.append({QStringLiteral("Duration"), formatDurationMs(qint64(timing.value(QStringLiteral("durationMs")).toDouble()))});
    }
    if (timing.contains(QStringLiteral("ttftMs"))) {
      rows.append({QStringLiteral("First token"), formatDurationMs(qint64(timing.value(QStringLiteral("ttftMs")).toDouble()))});
    }
    const double speed = timing.value(QStringLiteral("tokensPerSecond")).toDouble();
    if (speed > 0) rows.append({QStringLiteral("Speed"), QStringLiteral("%1 tok/s").arg(speed, 0, 'f', 1)});
  }
  for (const Row &row : rows) {
    auto *host = new QWidget(pop);
    auto *rowLayout = new QHBoxLayout(host);
    rowLayout->setContentsMargins(9, 4, 9, 4);
    rowLayout->setSpacing(20);
    rowLayout->addWidget(makeTextLabel(row.label, 11, theme().textSecondary, host));
    rowLayout->addStretch(1);
    rowLayout->addWidget(makeTextLabel(row.value, 11, theme().textPrimary, host, QFont::Medium));
    layout->addWidget(host);
  }

  const QSize hint = pop->sizeHint();
  pop->setFixedSize(qMax(214, hint.width()), hint.height());
  const QRect anchorRect = anchor->rect();
  const QPoint global = anchor->mapToGlobal(anchorRect.topLeft());
  const QScreen *screen = QGuiApplication::screenAt(global);
  const QRect available = screen ? screen->availableGeometry() : QRect(global, pop->size());
  int x = global.x();
  int y = global.y() + anchorRect.height() + 6;
  x = qBound(available.left(), x, qMax(available.left(), available.right() - pop->width()));
  if (y + pop->height() > available.bottom()) y = global.y() - pop->height() - 6;
  pop->move(x, y);
  pop->show();
}

// Antigravity-style collapsible files-changed card: compact summary header
// ("N files changed  +A -D  >") with Review/Undo on the right; expands on
// click into clean file rows that open each file's diff in the Review panel.
struct ChangeSummary {
  QString path;
  bool reverted = false;
  int additions = 0;
  int deletions = 0;
};

struct FileGlyphInfo {
  QString label;
  QColor color;
};

FileGlyphInfo fileGlyphFor(const QString &path, const Theme &t)
{
  const QString ext = QFileInfo(path).suffix().toLower();
  if (ext == QStringLiteral("cpp") || ext == QStringLiteral("cc") || ext == QStringLiteral("cxx")
      || ext == QStringLiteral("hpp") || ext == QStringLiteral("hh"))
    return {QStringLiteral("c++"), t.dark ? QColor(QStringLiteral("#7ea8d9")) : QColor(QStringLiteral("#3b6aa0"))};
  if (ext == QStringLiteral("c") || ext == QStringLiteral("h"))
    return {QStringLiteral("c"), t.dark ? QColor(QStringLiteral("#7ea8d9")) : QColor(QStringLiteral("#3b6aa0"))};
  if (ext == QStringLiteral("ts") || ext == QStringLiteral("tsx"))
    return {QStringLiteral("ts"), t.dark ? QColor(QStringLiteral("#7ba8d6")) : QColor(QStringLiteral("#356a9c"))};
  if (ext == QStringLiteral("js") || ext == QStringLiteral("jsx") || ext == QStringLiteral("mjs")
      || ext == QStringLiteral("cjs"))
    return {QStringLiteral("js"), t.dark ? QColor(QStringLiteral("#d4b880")) : QColor(QStringLiteral("#9a773c"))};
  if (ext == QStringLiteral("py"))
    return {QStringLiteral("py"), t.dark ? QColor(QStringLiteral("#8eb8ab")) : QColor(QStringLiteral("#3f756d"))};
  if (ext == QStringLiteral("rs"))
    return {QStringLiteral("rs"), t.dark ? QColor(QStringLiteral("#cf9274")) : QColor(QStringLiteral("#a05a38"))};
  if (ext == QStringLiteral("vue"))
    return {QStringLiteral("vue"), t.success};
  if (ext == QStringLiteral("json") || ext == QStringLiteral("yaml") || ext == QStringLiteral("yml")
      || ext == QStringLiteral("toml"))
    return {QStringLiteral("{}"), t.warning};
  if (ext == QStringLiteral("md") || ext == QStringLiteral("txt"))
    return {QStringLiteral("md"), t.textSecondary};
  if (ext == QStringLiteral("css") || ext == QStringLiteral("scss") || ext == QStringLiteral("html"))
    return {QStringLiteral("ui"), t.danger};
  return {QString(), t.textTertiary};
}

class ChangesCardFinal : public QWidget {
public:
  ChangesCardFinal(const QVector<ChangeSummary> &changes, QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    qint64 additions = 0;
    qint64 deletions = 0;
    int count = 0;
    for (const ChangeSummary &change : changes) {
      if (change.reverted) continue;
      ++count;
      additions += change.additions;
      deletions += change.deletions;
    }

    auto *head = new QWidget(this);
    head->setFixedHeight(42);
    head->setCursor(Qt::PointingHandCursor);
    head->setAttribute(Qt::WA_Hover);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(12, 0, 8, 0);
    headLayout->setSpacing(6);

    const Theme &t = theme();
    auto *summaryLabel = makeTextLabel(
        QStringLiteral("%1 file%2 changed").arg(count).arg(count == 1 ? QString() : QStringLiteral("s")),
        12.5, t.textPrimary, head, QFont::Medium);
    summaryLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    summaryLabel->setMinimumWidth(56);
    headLayout->addWidget(summaryLabel, 1);

    headLayout->addWidget(makeTextLabel(QStringLiteral("+%1").arg(additions), 11.5, t.success, head, QFont::Medium));
    headLayout->addWidget(makeTextLabel(QStringLiteral("-%1").arg(deletions), 11.5, t.danger, head, QFont::Medium));

    chevron_ = new QLabel(head);
    chevron_->setFixedSize(14, 14);
    chevron_->setAlignment(Qt::AlignCenter);
    headLayout->addWidget(chevron_);

    if (count > 0) {
      auto *undo = new ReviewActionButton(QStringLiteral("undo"), QStringLiteral("Undo"), true, head);
      undo->setToolTip(QStringLiteral("Revert these changes"));
      connect(undo, &QAbstractButton::clicked, this, [this] { if (onUndo) onUndo(); });
      headLayout->addWidget(undo);
    }
    auto *review = new ReviewActionButton(QStringLiteral("file-diff"), QStringLiteral("Review"), false, head);
    review->setToolTip(QStringLiteral("Open diff review"));
    connect(review, &QAbstractButton::clicked, this, [this] {
      if (onReview) onReview(firstPath_);
    });
    headLayout->addWidget(review);

    head->installEventFilter(this);
    layout->addWidget(head);

    // Collapsible file list (collapsed by default like Antigravity).
    bodyHost_ = new QWidget(this);
    auto *bodyOuter = new QVBoxLayout(bodyHost_);
    bodyOuter->setContentsMargins(0, 0, 0, 0);
    bodyOuter->setSpacing(0);

    auto *rowsHost = new QWidget(bodyHost_);
    auto *rowsLayout = new QVBoxLayout(rowsHost);
    rowsLayout->setContentsMargins(0, 4, 0, 4);
    rowsLayout->setSpacing(0);
    for (const ChangeSummary &change : changes) {
      if (firstPath_.isEmpty()) firstPath_ = change.path;
      auto *row = new ChangeRow(change, rowsHost);
      row->onClicked = [this](const QString &path) {
        if (onOpenChange) onOpenChange(path);
      };
      rowsLayout->addWidget(row);
    }

    if (changes.size() > 8) {
      auto *scroll = new QScrollArea(bodyHost_);
      scroll->setWidgetResizable(true);
      scroll->setFrameShape(QFrame::NoFrame);
      scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
      scroll->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
      scroll->viewport()->setAutoFillBackground(false);
      scroll->setWidget(rowsHost);
      rowsHost->setAutoFillBackground(false);
      scroll->setFixedHeight(8 * 34 + 8);
      bodyOuter->addWidget(scroll);
    } else {
      bodyOuter->addWidget(rowsHost);
    }

    bodyHost_->hide();
    layout->addWidget(bodyHost_);
    updateChevron();
  }

  std::function<void()> onUndo;
  std::function<void(const QString &)> onReview;
  std::function<void(const QString &)> onOpenChange;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (event->type() == QEvent::MouseButtonRelease) {
      auto *me = static_cast<QMouseEvent *>(event);
      if (me->button() == Qt::LeftButton) {
        toggleExpanded();
        return true;
      }
    }
    return QWidget::eventFilter(watched, event);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, painter, bounds, 10, backdrop::Level::Card)) {
      painter.setPen(QPen(t.border, 1));
      painter.setBrush(t.bgContainer);
      painter.drawRoundedRect(bounds, 10, 10);
      if (expanded_) {
        painter.setPen(QPen(t.borderTertiary, 1));
        painter.drawLine(QPointF(1, 42), QPointF(width() - 1, 42));
      }
    }
  }

private:
  void toggleExpanded()
  {
    expanded_ = !expanded_;
    bodyHost_->setVisible(expanded_);
    updateChevron();
    updateGeometry();
    update();
  }

  void updateChevron()
  {
    if (!chevron_) return;
    chevron_->setPixmap(iconPixmap(
        expanded_ ? QStringLiteral("chevron-down") : QStringLiteral("chevron-right"),
        12, theme().textTertiary, devicePixelRatioF()));
  }

  class ReviewActionButton : public QAbstractButton {
  public:
    ReviewActionButton(const QString &icon, const QString &label, bool ghost, QWidget *parent)
        : QAbstractButton(parent), icon_(icon), label_(label), ghost_(ghost)
    {
      setCursor(Qt::PointingHandCursor);
      setAttribute(Qt::WA_Hover);
      setFixedHeight(26);
      repaintOnThemeChange(this);
      const QFontMetrics fm(uiFont(12, QFont::Medium));
      setFixedWidth(fm.horizontalAdvance(label_) + 34);
    }

  protected:
    void paintEvent(QPaintEvent *) override
    {
      QPainter painter(this);
      painter.setRenderHint(QPainter::Antialiasing, true);
      const Theme &t = theme();
      const bool hot = underMouse() || isDown();
      const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
      if (!backdrop::surface(this, painter, bounds, 7,
                             ghost_ ? backdrop::Level::Control : backdrop::Level::Card)) {
        if (ghost_) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(hot ? t.bgHover : Qt::transparent);
        } else {
          painter.setPen(QPen(hot ? t.borderStrong : t.borderSecondary, 1));
          painter.setBrush(hot ? t.bgMuted : t.bgElevated);
        }
        painter.drawRoundedRect(bounds, 7, 7);
      }
      const QColor fg = hot ? t.textPrimary : (ghost_ ? t.textTertiary : t.textSecondary);
      paintIcon(painter, icon_, QRectF(8, (height() - 13) / 2.0, 13, 13), fg, 1.5);
      painter.setFont(uiFont(12, QFont::Medium));
      painter.setPen(fg);
      painter.drawText(QRectF(25, 0, width() - 31, height()), Qt::AlignVCenter | Qt::AlignLeft, label_);
    }

  private:
    QString icon_;
    QString label_;
    bool ghost_ = false;
  };

  class ChangeRow : public QWidget {
  public:
    explicit ChangeRow(const ChangeSummary &change, QWidget *parent)
        : QWidget(parent), path_(change.path)
    {
      setCursor(Qt::PointingHandCursor);
      setAttribute(Qt::WA_Hover);
      setFixedHeight(34);
      setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
      setToolTip(QStringLiteral("Open diff for ") + change.path);
      repaintOnThemeChange(this);

      auto *layout = new QHBoxLayout(this);
      layout->setContentsMargins(14, 0, 14, 0);
      layout->setSpacing(8);

      const Theme &t = theme();
      const FileGlyphInfo glyph = fileGlyphFor(change.path, t);
      if (!glyph.label.isEmpty()) {
        auto *ext = new QLabel(glyph.label, this);
        ext->setFont(codeFont(10));
        ext->setFixedWidth(24);
        ext->setAlignment(Qt::AlignCenter);
        QPalette ep;
        ep.setColor(QPalette::WindowText, glyph.color);
        ext->setPalette(ep);
        layout->addWidget(ext);
      } else {
        auto *ico = new QLabel(this);
        ico->setFixedSize(24, 16);
        ico->setAlignment(Qt::AlignCenter);
        ico->setPixmap(iconPixmap(QStringLiteral("file"), 13, t.textTertiary, devicePixelRatioF()));
        layout->addWidget(ico);
      }

      const QFileInfo fi(change.path);
      const QString baseName = fi.fileName().isEmpty() ? change.path : fi.fileName();
      const QString dirPath = fi.path() == QStringLiteral(".") ? QString() : fi.path();

      auto *baseLabel = makeTextLabel(baseName, 12, t.textPrimary, this, QFont::Medium);
      baseLabel->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
      layout->addWidget(baseLabel);

      if (!dirPath.isEmpty()) {
        auto *dirLabel = makeTextLabel(dirPath, 11.5, t.textMuted, this, QFont::Normal);
        dirLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        dirLabel->setToolTip(change.path);
        layout->addWidget(dirLabel, 1);
      } else {
        layout->addStretch(1);
      }

      if (change.reverted) {
        auto *badge = new ChipBox(t.bgMuted, 4, this);
        auto *badgeLayout = new QHBoxLayout(badge);
        badgeLayout->setContentsMargins(6, 1, 6, 1);
        badgeLayout->addWidget(makeTextLabel(QStringLiteral("reverted"), 9.5, t.textTertiary, badge));
        layout->addWidget(badge);
      }

      layout->addWidget(makeTextLabel(QStringLiteral("+%1").arg(change.additions), 11.5, t.success, this, QFont::Medium));
      layout->addWidget(makeTextLabel(QStringLiteral("-%1").arg(change.deletions), 11.5, t.danger, this, QFont::Medium));
    }

    std::function<void(const QString &)> onClicked;

  protected:
    void paintEvent(QPaintEvent *) override
    {
      if (!underMouse()) return;
      QPainter painter(this);
      if (backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 5,
                            backdrop::Level::Control)) return;
      painter.setPen(Qt::NoPen);
      painter.setBrush(theme().bgHover);
      painter.drawRect(rect());
    }

    void mousePressEvent(QMouseEvent *event) override
    {
      if (event->button() == Qt::LeftButton && onClicked) onClicked(path_);
      QWidget::mousePressEvent(event);
    }

  private:
    QString path_;
  };

  QString firstPath_;
  QLabel *chevron_ = nullptr;
  QWidget *bodyHost_ = nullptr;
  bool expanded_ = false;
};



// Visible marker for an automatic goal continuation round (stored with
// extra.goalRound): explains why a new turn started with no user prompt.
class GoalRoundRow : public QWidget {
public:
  explicit GoalRoundRow(const Message &message, QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 10, 0, 10);
    layout->setSpacing(8);
    layout->addStretch(1);
    auto *icon = new QLabel(this);
    icon->setPixmap(iconPixmap(QStringLiteral("target"), 13, theme().alpha(theme().textMuted, 0.8),
                               devicePixelRatioF()));
    icon->setFixedSize(16, 16);
    icon->setAlignment(Qt::AlignCenter);
    layout->addWidget(icon);
    const int round = int(message.extra.value(QStringLiteral("roundsStarted")).toDouble());
    const int maxRounds = int(message.extra.value(QStringLiteral("maxRounds")).toDouble());
    labelFull_ = QStringLiteral("Goal round %1/%2 \u2014 continuing: %3")
                     .arg(round)
                     .arg(maxRounds)
                     .arg(message.extra.value(QStringLiteral("objective")).toString());
    label_ = makeTextLabel(labelFull_, 11.5, theme().textMuted, this);
    label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    label_->setToolTip(labelFull_);
    label_->installEventFilter(this);
    // Ignored horizontal policy lets the label elide instead of widening the
    // row, but without a stretch factor the side stretches take all space and
    // the label collapses to zero width (only the target icon stayed visible).
    layout->addWidget(label_, 8);
    layout->addStretch(1);
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (watched == label_ && event->type() == QEvent::Resize && label_->width() > 0) {
      label_->setText(QFontMetrics(label_->font()).elidedText(labelFull_, Qt::ElideRight, label_->width()));
    }
    return QWidget::eventFilter(watched, event);
  }

private:
  QLabel *label_ = nullptr;
  QString labelFull_;
};

// A word-wrapped QLabel reports a roughly square size hint, so a short user
// message wraps two lines early instead of using the width the bubble has.
// Report the rich text's unwrapped width instead: the bubble's maximum width
// caps long messages, and height-for-width wraps them at the width handed out.
class BubbleLabel : public QLabel {
public:
  BubbleLabel(const QString &text, QWidget *parent) : QLabel(text, parent)
  {
    setTextFormat(Qt::RichText);
    setWordWrap(true);
  }

  QSize sizeHint() const override
  {
    QTextDocument doc;
    doc.setDefaultFont(font());
    doc.setHtml(text());
    const QMargins margins = contentsMargins();
    const int ideal = qCeil(doc.idealWidth()) + margins.left() + margins.right();
    return QSize(ideal, heightForWidth(ideal));
  }
};

// A thumbnail that opens its target on a left click (and therefore on a
// double click too: the first press already opens it).
class ClickableLabel : public QLabel {
public:
  using QLabel::QLabel;
  std::function<void()> onClick;

protected:
  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && onClick) {
      onClick();
      return;
    }
    QLabel::mousePressEvent(event);
  }
};

// ChipBox is click-through by default (stat pills sit inside buttons); an
// attachment chip is its own click target.
class ClickableChip : public ChipBox {
public:
  explicit ClickableChip(QWidget *parent = nullptr) : ChipBox(theme().bgSubtle, 6, parent)
  {
    setAttribute(Qt::WA_TransparentForMouseEvents, false);
  }
  std::function<void()> onClick;

protected:
  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && onClick) {
      onClick();
      return;
    }
    ChipBox::mousePressEvent(event);
  }
};

// Pasted attachments exist only as data URLs inside the session; opening one
// needs a file, so drop the bytes in the temp dir once and reuse that path.
QString materializeAttachment(const QByteArray &bytes, const QString &name)
{
  if (bytes.isEmpty()) return {};
  const QString fileName = QFileInfo(name).fileName().isEmpty()
      ? QStringLiteral("attachment") : QFileInfo(name).fileName();
  const QString digest = QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex().left(16));
  const QString suffix = QFileInfo(fileName).suffix();
  const QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                          .filePath(QStringLiteral("lazycoder-attachments"));
  QDir().mkpath(dir);
  const QString path = QDir(dir).filePath(
      digest + (suffix.isEmpty() ? QString() : QLatin1Char('.') + suffix));
  if (!QFileInfo::exists(path)) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return {};
    file.write(bytes);
  }
  return path;
}

class UserBubble : public QWidget {
public:
  explicit UserBubble(const Message &message, QWidget *parent = nullptr) : QWidget(parent), content_(message.content)
  {
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto *box = new BubbleBox(this);
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(14, 11, 14, 11);
    layout->setSpacing(0);
    // Inline attachment tokens render as accent spans, not raw links;
    // images show short sequential [imageN] labels instead of filenames.
    QString display;
    {
      const QString escaped = message.content.toHtmlEscaped();
      static const QRegularExpression tokenRe(
          QStringLiteral("\\[([^\\]\\n]{1,80})\\]\\(lazycoder-context://v1/(image|file)/[a-z0-9_-]+\\)"));
      int last = 0;
      int imageN = 0;
      for (auto it = tokenRe.globalMatch(escaped); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        display += escaped.mid(last, match.capturedStart() - last);
        const QString shown = match.captured(2) == QStringLiteral("image")
            ? QStringLiteral("image%1").arg(++imageN)
            : match.captured(1);
        display += QStringLiteral("<span style=\"color:%1;font-weight:600\">%2</span>")
                       .arg(theme().accent.name(), shown);
        last = match.capturedEnd();
      }
      display += escaped.mid(last);
    }
    auto *label = new BubbleLabel(display, box);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setFont(uiFont(13.5));
    QPalette palette;
    palette.setColor(QPalette::WindowText, theme().textPrimary);
    label->setPalette(palette);
    layout->addWidget(label);

    // renderAttachments: images from dataUrls, file chips otherwise.
    if (!message.attachments.isEmpty()) {
      auto *row = new QWidget(box);
      auto *rowLayout = new QHBoxLayout(row);
      rowLayout->setContentsMargins(0, 6, 0, 0);
      rowLayout->setSpacing(6);
      bool any = false;
      for (const QJsonValue &value : message.attachments) {
        const QJsonObject attachment = value.toObject();
        const QString dataUrl = attachment.value(QStringLiteral("dataUrl")).toString();
        const QString attachmentPath = attachment.value(QStringLiteral("path")).toString();
        const QString attachmentName =
            attachment.value(QStringLiteral("name")).toString(QStringLiteral("file"));
        const int comma = int(dataUrl.indexOf(QLatin1Char(',')));
        if (dataUrl.startsWith(QStringLiteral("data:")) && comma >= 0
            && dataUrl.mid(5, comma - 5).contains(QStringLiteral("image/"))) {
          const QByteArray bytes = QByteArray::fromBase64(dataUrl.mid(comma + 1).toLatin1());
          const QImage image = loadImageScaledFromData(bytes, 240);
          if (image.isNull()) continue;
          auto *thumb = new ClickableLabel(row);
          thumb->setPixmap(roundedPixmap(
              QPixmap::fromImage(image).scaled(240, 160, Qt::KeepAspectRatio, Qt::SmoothTransformation), 10));
          thumb->setCursor(Qt::PointingHandCursor);
          thumb->setToolTip(attachmentName);
          thumb->onClick = [this, attachmentPath, bytes, attachmentName] {
            const QString target = attachmentPath.isEmpty()
                ? materializeAttachment(bytes, attachmentName) : attachmentPath;
            if (!target.isEmpty() && onOpenFile) onOpenFile(target);
          };
          rowLayout->addWidget(thumb);
          any = true;
          continue;
        }
        auto *chip = new ClickableChip(row);
        auto *chipLayout = new QHBoxLayout(chip);
        chipLayout->setContentsMargins(7, 4, 7, 4);
        chipLayout->setSpacing(5);
        auto *icon = new QLabel(chip);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents);
        icon->setPixmap(iconPixmap(QStringLiteral("file"), 12, theme().textSecondary, devicePixelRatioF()));
        chipLayout->addWidget(icon);
        auto *nameLabel = makeTextLabel(attachmentName, 11, theme().textSecondary, chip);
        nameLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        chipLayout->addWidget(nameLabel);
        if (!attachmentPath.isEmpty()) {
          chip->setCursor(Qt::PointingHandCursor);
          chip->setToolTip(attachmentPath);
          chip->onClick = [this, attachmentPath] { if (onOpenFile) onOpenFile(attachmentPath); };
        }
        rowLayout->addWidget(chip);
        any = true;
      }
      rowLayout->addStretch(1);
      row->setVisible(any);
      layout->addWidget(row);
    }
    outer->addWidget(box);
    box->setMaximumWidth(790);
    box->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);

    // thread.js user actions: hover Copy text button under the bubble.
    auto *actions = new QWidget(this);
    auto *actionsLayout = new QHBoxLayout(actions);
    actionsLayout->setContentsMargins(0, 7, 0, 0);
    copyButton_ = new TextActionButton(QStringLiteral("copy"), QStringLiteral("Copy"), actions);
    copyButton_->hide();
    connect(copyButton_, &QAbstractButton::clicked, this, [this] {
      if (onCopy) onCopy(content_);
      copyButton_->setLabel(QStringLiteral("Copied"));
      QTimer::singleShot(1200, this, [this] { copyButton_->setLabel(QStringLiteral("Copy")); });
    });
    actionsLayout->addStretch(1);
    actionsLayout->addWidget(copyButton_);
    outer->addWidget(actions);

    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    setAttribute(Qt::WA_Hover);
  }

  std::function<void(const QString &)> onCopy;
  std::function<void(const QString &)> onOpenFile;

protected:
  void enterEvent(QEnterEvent *) override { if (copyButton_) copyButton_->show(); }
  void leaveEvent(QEvent *) override { if (copyButton_) copyButton_->hide(); }

private:
  class BubbleBox : public QWidget {
  public:
    explicit BubbleBox(QWidget *parent) : QWidget(parent) { repaintOnThemeChange(this); }

  protected:
    void paintEvent(QPaintEvent *) override
    {
      QPainter painter(this);
      painter.setRenderHint(QPainter::Antialiasing, true);
      const Theme &t = theme();
      // Primary-tinted bubble so the user's own turn reads as part of the
      // conversation surface, not a plain grey box. Dark charcoal keeps it
      // one step above the canvas (#282828), like the ZCode reference.
      const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
      if (backdrop::surface(this, painter, bounds, 16, backdrop::Level::Card)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.violetSoft);
        painter.drawRoundedRect(bounds, 16, 16);
      } else {
        const qreal fill = t.dark ? 0.08 : 0.12;
        painter.setPen(QPen(t.alpha(t.primary, fill + 0.10), 1));
        painter.setBrush(t.alpha(t.primary, fill));
        painter.drawRoundedRect(bounds, 18, 18);
      }
    }
  };

  QString content_;
  TextActionButton *copyButton_ = nullptr;
};

// Antigravity-style action bar beneath completed assistant messages:
// Copy, Fork/Retry, Thumbs up, Thumbs down + subtle muted timestamp.
class MessageFooter : public QWidget {
public:
  explicit MessageFooter(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(28);
    repaintOnThemeChange(this);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 4, 0, 0);
    layout->setSpacing(2);

    copy_ = new FooterIconButton(QStringLiteral("copy"), QStringLiteral("Copy response"), this);
    copy_->hide();
    connect(copy_, &QAbstractButton::clicked, this, [this] {
      if (onCopy) onCopy();
      copy_->setActive(true, theme().success, QStringLiteral("check"));
      QTimer::singleShot(1400, copy_, [this] {
        copy_->setActive(false, theme().textMuted, QStringLiteral("copy"));
      });
    });

    fork_ = new FooterIconButton(QStringLiteral("git-fork"), QStringLiteral("Retry response"), this);
    fork_->hide();
    connect(fork_, &QAbstractButton::clicked, this, [this] { if (onRetry) onRetry(); });

    thumbUp_ = new FooterIconButton(QStringLiteral("thumbs-up"), QStringLiteral("Good response"), this);
    thumbUp_->hide();
    connect(thumbUp_, &QAbstractButton::clicked, this, [this] {
      vote_ = (vote_ == 1) ? 0 : 1;
      syncVotes();
    });

    thumbDown_ = new FooterIconButton(QStringLiteral("thumbs-down"), QStringLiteral("Bad response"), this);
    thumbDown_->hide();
    connect(thumbDown_, &QAbstractButton::clicked, this, [this] {
      vote_ = (vote_ == -1) ? 0 : -1;
      syncVotes();
    });

    layout->addWidget(copy_);
    layout->addWidget(fork_);
    layout->addWidget(thumbUp_);
    layout->addWidget(thumbDown_);

    label_ = new QLabel(this);
    label_->setFont(uiFont(11));
    label_->setContentsMargins(6, 0, 0, 0);
    QPalette palette;
    palette.setColor(QPalette::WindowText, theme().textMuted);
    label_->setPalette(palette);
    layout->addWidget(label_);
    layout->addStretch(1);
  }

  void setError(const QString &error)
  {
    hasError_ = !error.isEmpty();
    label_->setText(error);
    QPalette palette;
    palette.setColor(QPalette::WindowText, hasError_ ? theme().danger : theme().textMuted);
    label_->setPalette(palette);
    updateActions();
  }

  void setTimestamp(qint64 epochMs)
  {
    if (hasError_ || epochMs <= 0) return;
    timestampMs_ = epochMs;
    refreshTimestamp();
  }

  void setActions(bool copy, bool retry)
  {
    hasCopy_ = copy;
    hasRetry_ = retry;
    updateActions();
  }

  void setHovered(bool hovered)
  {
    hovered_ = hovered;
    updateActions();
  }

  std::function<void()> onCopy;
  std::function<void()> onRetry;

private:
  class FooterIconButton : public QAbstractButton {
  public:
    FooterIconButton(const QString &icon, const QString &tip, QWidget *parent)
        : QAbstractButton(parent), icon_(icon)
    {
      setFixedSize(24, 24);
      setCursor(Qt::PointingHandCursor);
      setAttribute(Qt::WA_Hover);
      setToolTip(tip);
      repaintOnThemeChange(this);
    }

    void setActive(bool active, const QColor &color = QColor(), const QString &iconOverride = QString())
    {
      active_ = active;
      activeColor_ = color;
      if (!iconOverride.isEmpty()) icon_ = iconOverride;
      update();
    }

  protected:
    void paintEvent(QPaintEvent *) override
    {
      QPainter painter(this);
      painter.setRenderHint(QPainter::Antialiasing, true);
      const Theme &t = theme();
      const bool hot = underMouse() || isDown();
      if (hot) {
        if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6,
                               backdrop::Level::Control)) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(t.bgHover);
          painter.drawRoundedRect(rect(), 6, 6);
        }
      }
      const QColor color = active_ && activeColor_.isValid()
          ? activeColor_
          : (hot ? t.textPrimary : t.textMuted);
      paintIcon(painter, icon_, QRectF(5, 5, 14, 14), color, 1.5);
    }

  private:
    QString icon_;
    bool active_ = false;
    QColor activeColor_;
  };

  void syncVotes()
  {
    thumbUp_->setActive(vote_ == 1, theme().accent);
    thumbDown_->setActive(vote_ == -1, theme().danger);
  }

  void refreshTimestamp()
  {
    if (hasError_ || timestampMs_ <= 0) return;
    const qint64 delta = qMax<qint64>(0, nowMs() - timestampMs_);
    QString text;
    if (delta < 60 * 1000LL) text = QStringLiteral("just now");
    else if (delta < 60 * 60 * 1000LL) text = QStringLiteral("%1m ago").arg(delta / (60 * 1000LL));
    else if (delta < 24 * 60 * 60 * 1000LL) text = QStringLiteral("%1h ago").arg(delta / (60 * 60 * 1000LL));
    else {
      const qint64 days = delta / (24 * 60 * 60 * 1000LL);
      text = days < 30 ? QStringLiteral("%1d ago").arg(days)
                       : QStringLiteral("%1mo ago").arg(qMax<qint64>(1, days / 30));
    }
    label_->setText(text);
    QPalette palette;
    palette.setColor(QPalette::WindowText, theme().textMuted);
    label_->setPalette(palette);
  }

  void updateActions()
  {
    const bool showFeedback = hasCopy_ || hasRetry_;
    copy_->setVisible(hasCopy_);
    fork_->setVisible(hasRetry_);
    thumbUp_->setVisible(showFeedback);
    thumbDown_->setVisible(showFeedback);
    setVisible(hasError_ || showFeedback);
  }

  QLabel *label_ = nullptr;
  FooterIconButton *copy_ = nullptr;
  FooterIconButton *fork_ = nullptr;
  FooterIconButton *thumbUp_ = nullptr;
  FooterIconButton *thumbDown_ = nullptr;
  bool hovered_ = false;
  bool hasCopy_ = false;
  bool hasRetry_ = false;
  bool hasError_ = false;
  int vote_ = 0; // -1 down, 0 none, +1 up
  qint64 timestampMs_ = 0;
};

} // namespace


// ------------------------------------------------------------ AssistantMessage
// Live: working panel (chronological steps) above the trailing text.
// Finished: interleaved blocks (text / reasoning / retry / tool groups) with
// error card, continue button, changes card and usage pill — thread.js
// renderMessage + renderAssistantExtras.
class ThreadView::AssistantMessage : public QWidget {
public:
  explicit AssistantMessage(QWidget *parent = nullptr) : QWidget(parent)
  {
    setAttribute(Qt::WA_Hover);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    blocksHost_ = new QWidget(this);
    blocksLayout_ = new QVBoxLayout(blocksHost_);
    blocksLayout_->setContentsMargins(0, 0, 0, 0);
    blocksLayout_->setSpacing(12);
    blocksLayout_->addStretch(1);
    footer_ = new MessageFooter(this);
    layout->addWidget(blocksHost_);
    layout->addWidget(footer_);
    footer_->onCopy = [this] { if (onCopy) onCopy(content_); };
    footer_->onRetry = [this] { if (onRetry) onRetry(); };

    thinking_ = new ThinkingPanel(this);
    thinking_->onOpenSubagent = [this](const QString &childId) {
      if (onOpenSubagent) onOpenSubagent(childId);
    };
    thinking_->onOpenFile = [this](const QString &path) {
      if (onOpenFile) onOpenFile(path);
    };
    thinking_->onStopBrowser = [this] {
      if (onStopBrowser) onStopBrowser();
    };
    thinking_->hide();
    body_ = new MarkdownView(this);
    body_->hide();
    workingLine_ = new WorkingLine(blocksHost_);
    workingLine_->hide();

    renderTimer_ = new QTimer(this);
    renderTimer_->setSingleShot(true);
    renderTimer_->setInterval(50);
    connect(renderTimer_, &QTimer::timeout, this, [this] { refreshSteps(); });

    rateLimitTimer_ = new QTimer(this);
    rateLimitTimer_->setInterval(1000);
    connect(rateLimitTimer_, &QTimer::timeout, this, [this] {
      if (rateLimitResetAtMs_ <= 0 || !running_) {
        rateLimitTimer_->stop();
        return;
      }
      if (workingLine_) workingLine_->setHeading(rateLimitHeading());
      if (nowMs() >= rateLimitResetAtMs_) rateLimitTimer_->stop();
    });

    connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
      if (!message_.content.isEmpty() || !message_.parts.isEmpty()) setMessage(message_);
      else if (!bodyText_.isEmpty()) body_->setMarkdown(bodyText_);
    });
  }

  std::function<void(const QString &)> onCopy;
  std::function<void()> onRetry;
  std::function<void(const Message &)> onContinue;
  std::function<void(const QString &)> onOpenChange;
  std::function<void()> onUndo;
  std::function<void(const QString &)> onReview;
  std::function<void(const QString &)> onOpenSubagent;
  std::function<void(const QString &)> onOpenFile;
  std::function<void()> onStopBrowser;

  void setMessage(const Message &message)
  {
    if (renderTimer_ && renderTimer_->isActive()) renderTimer_->stop();
    message_ = message;
    content_ = message.content;
    parts_ = message.parts;
    tools_ = message.toolCalls;
    running_ = false;

    clearBlocks();

    QJsonArray timelineParts = message.parts;
    if (timelineParts.isEmpty()) {
      // Legacy message without a parts mirror: derive the same timeline the
      // live loop records (reasoning, text, tools).
      if (!message.reasoning.isEmpty()) {
        timelineParts.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("reasoning")},
                                         {QStringLiteral("text"), message.reasoning}});
      }
      if (!message.content.isEmpty()) {
        timelineParts.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                         {QStringLiteral("text"), message.content}});
      }
      for (const ToolCall &tool : message.toolCalls) {
        timelineParts.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")},
                                         {QStringLiteral("id"), tool.id}});
      }
    }
    QHash<QString, ToolCall> toolsById;
    for (const ToolCall &tool : message.toolCalls) toolsById.insert(tool.id, tool);
    const QVector<MsgPart> parsed = parseMsgParts(timelineParts);
    const QVector<MsgStep> steps = thinkingStepsOf(parsed, toolsById);
    const QString trailing = trailingTextOf(parsed);

    if (!steps.isEmpty()) {
      QVector<ThinkingPart> thinkingParts = toThinkingParts(steps);
      // Assign durations using the serialized tool timestamps: a thought lasts
      // from the previous tool's finish (or message creation) to the next
      // tool's start, capped at a minute. Tool-less turns (and a trailing
      // thought after the last tool) fall back to the turn timing.
      {
        const QJsonObject timing = message.extra.value(QStringLiteral("timing")).toObject();
        const qint64 workedMs = qint64(message.extra.value(QStringLiteral("workedMs")).toDouble());
        const qint64 timingDuration = qint64(timing.value(QStringLiteral("durationMs")).toDouble());
        qint64 turnEnd = message.createdAt;
        if (message.createdAt > 0) {
          const qint64 finishedAt = qint64(timing.value(QStringLiteral("finishedAt")).toDouble());
          if (finishedAt > 0) turnEnd = finishedAt;
          else if (workedMs > 0) turnEnd = message.createdAt + workedMs;
          else if (timingDuration > 0) turnEnd = message.createdAt + timingDuration;
        }
        // Fixtures without absolute timestamps can still carry a duration.
        qint64 totalFallback = 0;
        if (message.createdAt <= 0) {
          const qint64 startedAt = qint64(timing.value(QStringLiteral("startedAt")).toDouble());
          const qint64 finishedAt = qint64(timing.value(QStringLiteral("finishedAt")).toDouble());
          if (workedMs > 0) totalFallback = workedMs;
          else if (timingDuration > 0) totalFallback = timingDuration;
          else if (startedAt > 0 && finishedAt > startedAt) totalFallback = finishedAt - startedAt;
        }
        bool hasToolTimestamps = false;
        for (const ToolCall &call : message.toolCalls) {
          if (call.startedAt > 0) { hasToolTimestamps = true; break; }
        }
        qint64 prev = message.createdAt;
        for (int i = 0; i < thinkingParts.size(); ++i) {
          ThinkingPart &tp = thinkingParts[i];
          if (tp.kind == ThinkingPart::Tool) {
            const auto it = toolsById.constFind(tp.toolId);
            if (it != toolsById.constEnd() && it.value().startedAt > 0) {
              const ToolCall &c = it.value();
              prev = qMax(prev, c.finishedAt > 0 ? c.finishedAt : c.startedAt);
            }
            continue;
          }
          if (tp.kind != ThinkingPart::Reasoning) continue;
          qint64 nextTs = 0;
          for (int j = i + 1; j < thinkingParts.size(); ++j) {
            if (thinkingParts[j].kind != ThinkingPart::Tool) continue;
            const auto it = toolsById.constFind(thinkingParts[j].toolId);
            if (it != toolsById.constEnd() && it.value().startedAt > 0) {
              nextTs = it.value().startedAt;
              break;
            }
          }
          if (nextTs <= 0) nextTs = turnEnd;
          if (prev > 0 && nextTs > prev) {
            tp.durationMs = qMin<qint64>(nextTs - prev, 60000);
          } else if (totalFallback > 0 && !hasToolTimestamps) {
            tp.durationMs = qMin<qint64>(totalFallback, 60000);
          }
        }
      }
      auto *panel = new ThinkingPanel(blocksHost_);
      panel->onOpenSubagent = [this](const QString &childId) {
        if (onOpenSubagent) onOpenSubagent(childId);
      };
      panel->onOpenFile = [this](const QString &path) {
        if (onOpenFile) onOpenFile(path);
      };
      panel->setRunning(false);
      panel->setSteps(thinkingParts, message.toolCalls);
      panel->setVisible(true);
      blocksLayout_->insertWidget(blocksLayout_->count() - 1, panel);
    }
    if (!trailing.trimmed().isEmpty()) {
      auto *view = new MarkdownView(blocksHost_);
      view->setMarkdown(trailing);
      blocksLayout_->insertWidget(blocksLayout_->count() - 1, view);
    }

    // renderAssistantExtras: error card, continue, changes card; then pill.
    if (!message.error.isEmpty()) {
      blocksLayout_->insertWidget(blocksLayout_->count() - 1, new ErrorCardFinal(message.error, blocksHost_));
    }
    if (message.canContinue) {
      auto *host = new QWidget(blocksHost_);
      auto *hostLayout = new QHBoxLayout(host);
      hostLayout->setContentsMargins(0, 8, 0, 2);
      auto *button = new MiniPillButton(MiniPillButton::Continue, QStringLiteral("Continue"), host);
      connect(button, &QAbstractButton::clicked, this, [this] {
        if (onContinue) onContinue(message_);
      });
      hostLayout->addWidget(button);
      hostLayout->addStretch(1);
      blocksLayout_->insertWidget(blocksLayout_->count() - 1, host);
    }
    const QJsonArray changeValues = message.extra.value(QStringLiteral("changes")).toArray();
    if (!changeValues.isEmpty()) {
      QVector<ChangeSummary> changes;
      for (const QJsonValue &value : changeValues) {
        if (!value.isObject()) continue;
        const QJsonObject obj = value.toObject();
        ChangeSummary summary;
        summary.path = obj.value(QStringLiteral("path")).toString();
        summary.reverted = obj.value(QStringLiteral("reverted")).toBool();
        if (obj.contains(QStringLiteral("additions")) || obj.contains(QStringLiteral("deletions"))) {
          summary.additions = obj.value(QStringLiteral("additions")).toInt();
          summary.deletions = obj.value(QStringLiteral("deletions")).toInt();
        } else {
          const QPair<int, int> stats = diffStats(obj.value(QStringLiteral("before")).toString(),
                                                  obj.value(QStringLiteral("after")).toString());
          summary.additions = stats.first;
          summary.deletions = stats.second;
        }
        changes.append(summary);
      }
      if (!changes.isEmpty()) {
        auto *card = new ChangesCardFinal(changes, blocksHost_);
        card->onOpenChange = [this](const QString &path) { if (onOpenChange) onOpenChange(path); };
        card->onReview = [this](const QString &path) { if (onReview) onReview(path); };
        card->onUndo = [this] { if (onUndo) onUndo(); };
        auto *host = new QWidget(blocksHost_);
        auto *hostLayout = new QVBoxLayout(host);
        hostLayout->setContentsMargins(0, 10, 0, 4);
        hostLayout->addWidget(card);
        blocksLayout_->insertWidget(blocksLayout_->count() - 1, host);
      }
    }
    if (!message.usage.isEmpty()) {
      const qint64 total = qint64(message.usage.value(QStringLiteral("totalTokens")).toDouble())
          ? qint64(message.usage.value(QStringLiteral("totalTokens")).toDouble())
          : qint64(message.usage.value(QStringLiteral("inputTokens")).toDouble())
                + qint64(message.usage.value(QStringLiteral("outputTokens")).toDouble());
      const double speed = message.extra.value(QStringLiteral("timing")).toObject()
                               .value(QStringLiteral("tokensPerSecond")).toDouble();
      auto *pill = new UsagePillButton(total, speed, blocksHost_);
      const QJsonObject usage = message.usage;
      const QJsonObject timing = message.extra.value(QStringLiteral("timing")).toObject();
      const QString model = message.extra.value(QStringLiteral("model")).toString();
      connect(pill, &QAbstractButton::clicked, this, [pill, usage, timing, model] {
        showUsagePopover(pill, usage, timing, model);
      });
      auto *host = new QWidget(blocksHost_);
      auto *hostLayout = new QHBoxLayout(host);
      hostLayout->setContentsMargins(0, 8, 0, 0);
      hostLayout->addWidget(pill);
      hostLayout->addStretch(1);
      blocksLayout_->insertWidget(blocksLayout_->count() - 1, host);
    }

    footer_->setTimestamp(message.createdAt > 0 ? message.createdAt : nowMs());
    footer_->setActions(!message.content.isEmpty(), true);
  }

  void setStreaming(const LiveStream &live)
  {
    clearBlocks();
    content_ = live.content;
    message_.content = live.content;
    parts_ = live.parts;
    tools_ = live.toolCalls;
    startedAt_ = live.startedAt > 0 ? live.startedAt : nowMs();
    reasoning_ = live.reasoning;
    running_ = true;
    rateLimitResetAtMs_ = live.rateLimitResetAtMs;
    if (rateLimitResetAtMs_ > 0 && rateLimitTimer_) rateLimitTimer_->start();
    blocksLayout_->insertWidget(blocksLayout_->count() - 1, thinking_);
    blocksLayout_->insertWidget(blocksLayout_->count() - 1, body_);
    blocksLayout_->insertWidget(blocksLayout_->count() - 1, workingLine_);
    thinking_->setRunning(true);
    workingLine_->setStatus(QStringLiteral("Thinking"));
    workingLine_->setHeading(reasoningHeading(reasoning_));
    workingLine_->setRunning(true);
    workingLine_->setElapsed(qMax<qint64>(0, nowMs() - startedAt_));
    workingLine_->show();
    refreshSteps();
    footer_->setActions(false, false);
  }

  void begin()
  {
    clearBlocks();
    startedAt_ = nowMs();
    running_ = true;
    rateLimitResetAtMs_ = 0;
    if (rateLimitTimer_) rateLimitTimer_->stop();
    content_.clear();
    parts_ = QJsonArray();
    tools_.clear();
    bodyText_.clear();
    reasoning_.clear();
    blocksLayout_->insertWidget(blocksLayout_->count() - 1, thinking_);
    blocksLayout_->insertWidget(blocksLayout_->count() - 1, body_);
    blocksLayout_->insertWidget(blocksLayout_->count() - 1, workingLine_);
    thinking_->setRunning(true);
    thinking_->setVisible(true);
    if (uiAnimationsEnabled()) fadeIn(thinking_, 260);
    workingLine_->setElapsed(0);
    workingLine_->setStatus(QStringLiteral("Thinking"));
    workingLine_->setHeading(QString());
    workingLine_->setRunning(true);
    workingLine_->show();
    body_->hide();
    footer_->setActions(false, false);
  }

  void appendText(const QString &delta)
  {
    content_ += delta;
    partsBuffer_.append(parts_, QStringLiteral("text"), delta);
    if (!renderTimer_->isActive()) renderTimer_->start();
  }

  void appendReasoning(const QString &delta)
  {
    reasoning_ += delta;
    partsBuffer_.append(parts_, QStringLiteral("reasoning"), delta);
    workingLine_->setHeading(reasoningHeading(reasoning_));
    // Same 50ms coalescing as text: a synchronous re-parse + markdown
    // re-render per delta is O(n^2) on reasoning-heavy streams.
    if (!renderTimer_->isActive()) renderTimer_->start();
  }

  void toolStarted(const ToolCall &call)
  {
    partsBuffer_.flush(parts_);
    tools_.append(call);
    appendMessageToolPart(parts_, call.id);
    refreshSteps();
  }

  void toolUpdated(const ToolCall &call)
  {
    bool changed = false;
    for (ToolCall &tool : tools_) {
      if (tool.id != call.id) continue;
      if (tool.status != call.status || tool.name != call.name || tool.input != call.input
          || tool.extra != call.extra || tool.output != call.output
          || tool.startedAt != call.startedAt || tool.finishedAt != call.finishedAt) {
        tool = call;
        changed = true;
      }
      break;
    }
    if (!changed) return;
    thinking_->updateTool(call);
    refreshWorkingLineForTools();
  }

  void toolOutput(const QString &callId, const QString &chunk)
  {
    for (const ToolCall &tool : tools_) {
      if (tool.id == callId && tool.status != QStringLiteral("running")) return;
    }
    thinking_->appendToolOutput(callId, chunk);
  }

  void retryStatus(int attempt, const QString &messageText, qint64 delayMs)
  {
    partsBuffer_.flush(parts_);
    appendMessageRetryPart(parts_, attempt, messageText, delayMs);
    refreshSteps();
  }

  void rateLimitWaiting(qint64 resetAtMs, const QString &messageText)
  {
    Q_UNUSED(messageText);
    if (resetAtMs <= 0) {
      rateLimitResetAtMs_ = 0;
      if (rateLimitTimer_) rateLimitTimer_->stop();
      if (running_) refreshWorkingLineForTools();
      return;
    }
    rateLimitResetAtMs_ = resetAtMs;
    if (!workingLine_) return;
    workingLine_->setStatus(QStringLiteral("Waiting"));
    workingLine_->setHeading(rateLimitHeading());
    workingLine_->setRunning(true);
    workingLine_->show();
    if (rateLimitTimer_ && !rateLimitTimer_->isActive()) rateLimitTimer_->start();
  }

  void finish()
  {
    running_ = false;
    rateLimitResetAtMs_ = 0;
    if (rateLimitTimer_) rateLimitTimer_->stop();
    if (renderTimer_->isActive()) renderTimer_->stop();
    refreshSteps(); // flushes coalesced reasoning/text deltas (incl. applyTrailing)
    body_->finalizeStreaming(); // exact full render after incremental streaming
    thinking_->setRunning(false);
    workingLine_->setRunning(false);
    workingLine_->hide();
    footer_->setTimestamp(nowMs());
    footer_->setActions(!content_.isEmpty(), true);
    // A round that produced nothing visible (e.g. marker-only goal reply)
    // must not leave a bare stub behind.
    if (content_.trimmed().isEmpty() && tools_.isEmpty()) hide();
  }

  void fail(const QString &error)
  {
    running_ = false;
    rateLimitResetAtMs_ = 0;
    if (rateLimitTimer_) rateLimitTimer_->stop();
    if (renderTimer_->isActive()) renderTimer_->stop();
    refreshSteps();
    body_->finalizeStreaming();
    thinking_->setRunning(false);
    workingLine_->setRunning(false);
    workingLine_->hide();
    footer_->setError(error.isEmpty() ? QStringLiteral("Stopped") : error);
    footer_->setActions(!content_.isEmpty(), true);
  }

protected:
  void enterEvent(QEnterEvent *) override { footer_->setHovered(true); }
  void leaveEvent(QEvent *) override { footer_->setHovered(false); }

private:
  void clearBlocks()
  {
    if (renderTimer_ && renderTimer_->isActive()) renderTimer_->stop();
    if (thinking_) thinking_->hide();
    if (body_) body_->hide();
    if (workingLine_) workingLine_->hide();
    while (blocksLayout_->count() > 1) {
      QLayoutItem *item = blocksLayout_->takeAt(0);
      if (QWidget *widget = item->widget()) {
        if (widget != thinking_ && widget != body_ && widget != workingLine_) widget->deleteLater();
        else widget->hide();
      }
      delete item;
    }
  }

  void refreshSteps()
  {
    partsBuffer_.flush(parts_);
    const QVector<MsgPart> parsed = parseMsgParts(parts_);
    QHash<QString, ToolCall> toolsById;
    for (const ToolCall &tool : tools_) toolsById.insert(tool.id, tool);
    const QVector<MsgStep> steps = thinkingStepsOf(parsed, toolsById);
    thinking_->setSteps(toThinkingParts(steps), tools_);
    thinking_->setVisible(running_ || !steps.isEmpty());
    if (workingLine_) {
      if (rateLimitResetAtMs_ > 0) {
        workingLine_->setStatus(QStringLiteral("Waiting"));
        workingLine_->setHeading(rateLimitHeading());
      } else {
        QString heading = reasoningHeading(reasoning_);
        if (heading.isEmpty()) {
          for (int i = parsed.size() - 1; i >= 0; --i) {
            if (parsed[i].type == QStringLiteral("reasoning")) {
              heading = reasoningHeading(parsed[i].text);
              break;
            }
          }
        }
        workingLine_->setHeading(heading);
        QString status = QStringLiteral("Thinking");
        for (const ToolCall &tool : tools_) {
          if (tool.status == QStringLiteral("running")) { status = QStringLiteral("Working"); break; }
        }
        if (status == QStringLiteral("Thinking")) {
          QString lastType;
          for (int i = parsed.size() - 1; i >= 0; --i) {
            if (!parsed[i].text.trimmed().isEmpty() || parsed[i].type != QStringLiteral("text")) {
              lastType = parsed[i].type;
              break;
            }
          }
          if (!lastType.isEmpty() && lastType != QStringLiteral("reasoning")) status = QStringLiteral("Working");
        }
        workingLine_->setStatus(status);
      }
    }
    // Text that stopped being trailing becomes a note step; the body only
    // ever shows the current trailing text.
    applyTrailing(parsed);
  }

  QString rateLimitHeading() const
  {
    if (rateLimitResetAtMs_ <= 0) return QString();
    const qint64 now = nowMs();
    const qint64 remaining = rateLimitResetAtMs_ - now;
    if (remaining > 0 && remaining < 60 * 1000)
      return QStringLiteral("Rate limit reached · Resets in %1s").arg((remaining + 999) / 1000);
    return QStringLiteral("Rate limit reached · %1")
        .arg(usageResetDescription(rateLimitResetAtMs_, now));
  }

  void refreshWorkingLineForTools()
  {
    if (!workingLine_) return;
    if (rateLimitResetAtMs_ > 0) {
      workingLine_->setStatus(QStringLiteral("Waiting"));
      workingLine_->setHeading(rateLimitHeading());
      return;
    }
    workingLine_->setHeading(reasoningHeading(reasoning_));
    bool anyRunning = false;
    for (const ToolCall &tool : tools_) {
      if (tool.status == QStringLiteral("running")) { anyRunning = true; break; }
    }
    QString status = anyRunning ? QStringLiteral("Working") : QStringLiteral("Thinking");
    if (!anyRunning) {
      QString lastType;
      for (int i = parts_.size() - 1; i >= 0; --i) {
        const QJsonObject obj = parts_.at(i).toObject();
        const QString type = obj.value(QStringLiteral("type")).toString();
        const QString text = obj.value(QStringLiteral("text")).toString();
        if (!text.trimmed().isEmpty() || type != QStringLiteral("text")) {
          lastType = type;
          break;
        }
      }
      if (!lastType.isEmpty() && lastType != QStringLiteral("reasoning")) status = QStringLiteral("Working");
    }
    workingLine_->setStatus(status);
  }

  void applyTrailing(const QVector<MsgPart> &parsed)
  {
    const QString trailing = trailingTextOf(parsed);
    if (trailing == bodyText_) return;
    const bool wasEmpty = bodyText_.isEmpty();
    bodyText_ = trailing;
    body_->setVisible(!trailing.isEmpty());
    if (!trailing.isEmpty()) {
      body_->setMarkdown(trailing);
      // ZCode `zcode-stream-text-in` (260ms smooth fade-in on first appearance)
      if (wasEmpty && running_) fadeIn(body_, 260);
    }
  }

  QWidget *blocksHost_ = nullptr;
  QVBoxLayout *blocksLayout_ = nullptr;
  ThinkingPanel *thinking_ = nullptr;
  MarkdownView *body_ = nullptr;
  WorkingLine *workingLine_ = nullptr;
  MessageFooter *footer_ = nullptr;
  QTimer *renderTimer_ = nullptr;
  QTimer *rateLimitTimer_ = nullptr;
  qint64 rateLimitResetAtMs_ = 0;
  Message message_;
  QString content_;
  QString bodyText_;
  QString reasoning_;
  QJsonArray parts_;
  PartDeltaBuffer partsBuffer_;
  QVector<ToolCall> tools_;
  qint64 startedAt_ = 0;
  bool running_ = false;
};

// ------------------------------------------------------------------ ThreadView
namespace {

// Invisible edge strip beside the conversation column (DeepSeek Harness
// width handles): dragging grows or shrinks the column, a hover shows a slim
// accent bar so the affordance is discoverable.
class WidthHandle : public QWidget {
public:
  explicit WidthHandle(QWidget *parent) : QWidget(parent)
  {
    setCursor(Qt::SizeHorCursor);
    setAttribute(Qt::WA_Hover);
    setMouseTracking(true);
  }

  // One step of pointer travel (px, positive = right) per move event.
  std::function<void(int step)> onDrag;
  std::function<void()> onCommit;
  std::function<void()> onReset; // double click: back to the adaptive width

protected:
  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
    pressX_ = event->globalPosition().x();
    lastX_ = pressX_;
    dragging_ = true;
    update();
    event->accept();
  }

  void mouseMoveEvent(QMouseEvent *event) override
  {
    if (!dragging_) return;
    const qreal x = event->globalPosition().x();
    const int step = qRound(x - lastX_);
    if (step == 0) return;
    lastX_ = x;
    if (onDrag) onDrag(step);
  }

  void mouseReleaseEvent(QMouseEvent *event) override
  {
    if (dragging_ && event->button() == Qt::LeftButton) {
      dragging_ = false;
      update();
      if (onCommit) onCommit();
    }
    QWidget::mouseReleaseEvent(event);
  }

  void mouseDoubleClickEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && onReset) {
      onReset();
      event->accept();
      return;
    }
    QWidget::mouseDoubleClickEvent(event);
  }

  void enterEvent(QEnterEvent *) override { hovered_ = true; update(); }
  void leaveEvent(QEvent *) override { hovered_ = false; update(); }

  void paintEvent(QPaintEvent *) override
  {
    if (!hovered_ && !dragging_) return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(theme().alpha(theme().primary, dragging_ ? 0.8 : 0.45));
    painter.drawRoundedRect(QRectF(width() / 2.0 - 1.5, 10, 3, height() - 20), 1.5, 1.5);
  }

private:
  bool dragging_ = false;
  bool hovered_ = false;
  qreal pressX_ = 0;
  qreal lastX_ = 0;
};

} // namespace

void ThreadView::paintEvent(QPaintEvent *)
{
  if (!backdrop::active()) return;
  QPainter painter(this);
  backdrop::surface(this, painter, QRectF(rect()), 0, backdrop::Level::Panel);
}

ThreadView::ThreadView(QWidget *parent) : QWidget(parent)
{
  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  scroll_ = new ScrollArea(this);
  scroll_->setBackgroundRole(false);
  // Prevent QScrollArea from inflating the content height using a narrow
  // fallback minimumSizeHint() (which leaves thousands of blank pixels in the
  // trailing stretch spacer below the last message on long wrapped chats).
  class ThreadContentWidget : public QWidget {
  public:
    explicit ThreadContentWidget(QWidget *parent = nullptr) : QWidget(parent) {}
    int exactHeight() const
    {
      auto *lay = qobject_cast<QVBoxLayout *>(layout());
      if (!lay) return QWidget::minimumSizeHint().height();
      const QMargins m = lay->contentsMargins();
      const int availW = qMax(0, width() - m.left() - m.right());
      int total = m.top() + m.bottom();
      int visibleCount = 0;
      for (int i = 0; i < lay->count(); ++i) {
        QLayoutItem *item = lay->itemAt(i);
        QWidget *w = item ? item->widget() : nullptr;
        if (!w || w->isHidden()) continue;
        ++visibleCount;
        int ih = (availW > 0 && w->hasHeightForWidth())
            ? w->heightForWidth(availW)
            : w->sizeHint().height();
        ih = qMax(ih, w->minimumHeight());
        total += ih;
      }
      if (visibleCount > 1) total += (visibleCount - 1) * lay->spacing();
      return total;
    }
    QSize minimumSizeHint() const override { return QSize(0, exactHeight()); }
    QSize sizeHint() const override
    {
      return QSize(layout() ? layout()->sizeHint().width() : 0, exactHeight());
    }
  };
  content_ = new ThreadContentWidget;
  layout_ = new QVBoxLayout(content_);
  layout_->setContentsMargins(26, 22, 26, 32);
  layout_->setSpacing(16);
  layout_->addStretch(1);
  scroll_->setWidget(content_);
  // QScrollArea::setWidget() enables autoFillBackground on the content host;
  // keep it transparent so ThreadView's glass panel shows through.
  content_->setAutoFillBackground(false);
  content_->installEventFilter(this);
  outer->addWidget(scroll_);

  empty_ = new QWidget(content_);
  auto *emptyLayout = new QVBoxLayout(empty_);
  emptyLayout->setContentsMargins(0, 70, 0, 0);
  emptyLayout->setSpacing(10);
  auto *art = new QLabel(empty_);
  art->setAlignment(Qt::AlignCenter);
  const QPixmap illustration(QStringLiteral(":/resources/empty-discussion.webp"));
  if (!illustration.isNull()) {
    art->setPixmap(illustration.scaled(112, 112, Qt::KeepAspectRatio, Qt::SmoothTransformation));
  }
  auto *title = new QLabel(QStringLiteral("Start a task"), empty_);
  title->setAlignment(Qt::AlignCenter);
  title->setFont(uiFont(14, QFont::Medium));
  QPalette titlePalette;
  titlePalette.setColor(QPalette::WindowText, theme().textSecondary);
  title->setPalette(titlePalette);
  auto *subtitle = new QLabel(QStringLiteral("Describe what you want to change. LazyCode will explore the project and propose a diff."), empty_);
  subtitle->setAlignment(Qt::AlignCenter);
  subtitle->setWordWrap(true);
  subtitle->setFont(uiFont(12));
  QPalette subtitlePalette;
  subtitlePalette.setColor(QPalette::WindowText, theme().textMuted);
  subtitle->setPalette(subtitlePalette);
  emptyLayout->addWidget(art);
  emptyLayout->addWidget(title);
  emptyLayout->addWidget(subtitle);
  layout_->insertWidget(0, empty_);

  connect(scroll_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
    stickToBottom_ = value >= scroll_->verticalScrollBar()->maximum() - 60;
    if (jump_) jump_->setVisible(!stickToBottom_);
  });
  connect(scroll_->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int maximum) {
    if (stickToBottom_) scroll_->verticalScrollBar()->setValue(maximum);
  });

  auto *jump = new IconButton(QStringLiteral("chevron-down"), 14, this);
  jump->setFixedSize(28, 28);
  jump->setRadius(14);
  jump->setToolTip(QStringLiteral("Scroll to latest"));
  jump->hide();
  connect(jump, &QAbstractButton::clicked, this, &ThreadView::scrollToBottom);
  jump_ = jump;

  // Width handles beside the conversation column (hidden while the window is
  // too narrow to leave a gutter). They sit above the scroll area and are
  // positioned from the column geometry in updateContentWidth().
  auto *left = new WidthHandle(this);
  auto *right = new WidthHandle(this);
  left->setObjectName(QStringLiteral("conversationWidthHandle"));
  right->setObjectName(QStringLiteral("conversationWidthHandle"));
  leftHandle_ = left;
  rightHandle_ = right;
  left->hide();
  right->hide();
  const auto wireHandle = [this](WidthHandle *handle, bool leftSide) {
    handle->onDrag = [this, leftSide](int step) {
      const int viewport = width();
      const int base = widthPreference_ > 0 ? widthPreference_ : contentWidth_;
      const int maxWidth = qMax(metrics::chatContentMin, viewport - metrics::chatEdgeBudget);
      // The column is centred, so both edges move: one pointer pixel is two
      // width pixels.
      widthPreference_ = qBound(metrics::chatContentMin,
                                base + (leftSide ? -step : step) * 2, maxWidth);
      updateContentWidth();
    };
    handle->onCommit = [this] { emit contentWidthChanged(widthPreference_); };
    handle->onReset = [this] {
      widthPreference_ = 0;
      updateContentWidth();
      emit contentWidthChanged(0);
    };
  };
  wireHandle(left, true);
  wireHandle(right, false);

  loader_ = new GlisseLoaderOverlay(this);
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
    clearSessionCache();
  });
}

bool ThreadView::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == content_ && event->type() == QEvent::LayoutRequest && !layoutSyncPending_) {
    layoutSyncPending_ = true;
    QTimer::singleShot(0, this, [this] {
      layoutSyncPending_ = false;
      if (!scroll_ || !content_ || !layout_) return;
      const int viewportW = scroll_->viewport()->width();
      const int viewportH = scroll_->viewport()->height();
      if (viewportW <= 0) return;
      // Child rows can change height without the scroll area noticing (a
      // wrapped note shrinking after its first layout, or a work group
      // expanding). Read the activated layout's item geometries instead of
      // re-running QScrollArea's sizeHint pass (which walked every message
      // and made each open/close animation frame O(history)).
      const QMargins m = layout_->contentsMargins();
      int total = m.top() + m.bottom();
      int visible = 0;
      for (int i = 0; i < layout_->count(); ++i) {
        QLayoutItem *item = layout_->itemAt(i);
        QWidget *w = item ? item->widget() : nullptr;
        if (!w || w->isHidden()) continue;
        ++visible;
        total += qMax(item->geometry().height(), w->minimumHeight());
      }
      if (visible > 1) total += (visible - 1) * layout_->spacing();
      const int targetH = qMax(total, viewportH);
      if (content_->width() != viewportW || content_->height() != targetH)
        content_->resize(viewportW, targetH);
      if (QScrollBar *bar = scroll_->verticalScrollBar()) {
        const int max = qMax(0, total - viewportH);
        if (bar->maximum() != max || bar->pageStep() != viewportH) {
          bar->setPageStep(viewportH);
          bar->setRange(0, max);
        }
      }
    });
  }
  return QWidget::eventFilter(watched, event);
}

void ThreadView::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  updateContentWidth();
  if (loader_ && loader_->isVisible()) loader_->setGeometry(rect());
  if (jump_) jump_->move((width() - jump_->width()) / 2, height() - jump_->height() - 18);
}

void ThreadView::setContentWidthPreference(int width)
{
  widthPreference_ = qMax(0, width);
  updateContentWidth();
}

void ThreadView::setWidthHandlesEnabled(bool enabled)
{
  handlesEnabled_ = enabled;
  updateContentWidth();
}

// DeepSeek Harness conversation column: centred, adaptive by default and
// overridden by the dragged preference. The scroll area keeps the full pane
// width (scrollbar at the pane edge); only the inner column narrows.
void ThreadView::updateContentWidth()
{
  if (!layout_) return;
  // The scroll area fills this widget; its viewport lags one layout pass
  // behind in resizeEvent, so measure the ThreadView itself.
  const int viewport = width();
  if (viewport <= 0) return;
  const int previous = contentWidth_;
  contentWidth_ = qMin(metrics::chatContentWidth(viewport, widthPreference_),
                       qMax(0, viewport - 32));
  const int side = qMax(16, (viewport - contentWidth_) / 2);
  layout_->setContentsMargins(side, 22, side, 32);
  positionWidthHandles(side);
  if (contentWidth_ != previous) emit columnWidthChanged(contentWidth_);
}

void ThreadView::positionWidthHandles(int side)
{
  if (!leftHandle_ || !rightHandle_) return;
  const int handleWidth = 12;
  const bool visible = handlesEnabled_ && side >= handleWidth + 8;
  leftHandle_->setVisible(visible);
  rightHandle_->setVisible(visible);
  if (!visible) return;
  leftHandle_->setGeometry(side - handleWidth - 4, 0, handleWidth, height());
  rightHandle_->setGeometry(side + contentWidth_ + 4, 0, handleWidth, height());
  leftHandle_->raise();
  rightHandle_->raise();
}

void ThreadView::clearSessionCache()
{
  for (auto it = sessionCache_.begin(); it != sessionCache_.end(); ++it) {
    if (it.value().content && it.value().content != content_) {
      it.value().content->deleteLater();
    }
  }
  sessionCache_.clear();
  sessionCacheOrder_.clear();
  activeCacheKey_.clear();
}

void ThreadView::clearMessages()
{
  live_.clear();
  while (layout_->count() > 2) { // keep the empty widget and the stretch
    QLayoutItem *item = layout_->takeAt(1);
    if (QWidget *widget = item->widget()) {
      widget->hide();
      widget->deleteLater();
    }
    delete item;
  }
}

QString ThreadView::stripUserPrefixFrom(const QString &content) const
{
  if (stripUserPrefix_.isEmpty() || !content.startsWith(stripUserPrefix_)) return content;
  const int sep = content.indexOf(QStringLiteral("\n---\n"), stripUserPrefix_.size());
  return sep >= 0 ? content.mid(sep + 5) : content;
}

void ThreadView::addUserMessage(const Message &inputMessage)
{
  Message shownMessage = inputMessage;
  shownMessage.content = stripUserPrefixFrom(inputMessage.content);
  const Message &message = shownMessage;
  if (message.extra.contains(QStringLiteral("compaction"))) {
    auto *card = new CompactionCard(message, [this] { emit uncompactRequested(); }, content_);
    auto *row = new QWidget(content_);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 10, 0, 10);
    layout->addWidget(card, 1);
    layout_->insertWidget(layout_->count() - 1, row);
    return;
  }
  if (message.extra.value(QStringLiteral("goalRound")).toBool()) {
    auto *row = new GoalRoundRow(message, content_);
    layout_->insertWidget(layout_->count() - 1, row);
    return;
  }
  if (message.extra.value(QStringLiteral("taskResult")).toBool()) {
    // Background subagent completion notice, rendered like a goal-round row.
    auto *row = new QWidget(content_);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 10, 0, 10);
    rowLayout->setSpacing(8);
    rowLayout->addStretch(1);
    auto *icon = new QLabel(row);
    icon->setPixmap(iconPixmap(QStringLiteral("bot"), 13, theme().alpha(theme().textMuted, 0.8),
                               devicePixelRatioF()));
    icon->setFixedSize(16, 16);
    icon->setAlignment(Qt::AlignCenter);
    rowLayout->addWidget(icon);
    const QString headline = message.extra.value(QStringLiteral("description")).toString().section(
        QLatin1Char('\n'), 0, 0);
    auto *label = makeTextLabel(headline.isEmpty() ? QStringLiteral("Background task finished") : headline,
                                11.5, theme().textMuted, row);
    label->setToolTip(message.content);
    rowLayout->addWidget(label);
    rowLayout->addStretch(1);
    layout_->insertWidget(layout_->count() - 1, row);
    return;
  }
  auto *bubble = new UserBubble(message, content_);
  bubble->onCopy = [this](const QString &text) { emit copyRequested(text); };
  bubble->onOpenFile = [this](const QString &path) { emit fileOpenRequested(path); };
  auto *row = new QWidget(content_);
  auto *layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 16, 0, 16);
  // T3 user rows: right-aligned bubble (items-end), max ~80% of the column.
  layout->addStretch(1);
  layout->addWidget(bubble, 0, Qt::AlignRight);
  layout_->insertWidget(layout_->count() - 1, row);
}

void ThreadView::addAssistantMessage(const Message &message)
{
  // Marker-only/empty rounds render nothing instead of a stray stub.
  bool hasPartText = false;
  for (const QJsonValue &part : message.parts) {
    if (!part.toObject().value(QStringLiteral("text")).toString().trimmed().isEmpty()) hasPartText = true;
  }
  if (message.content.trimmed().isEmpty() && message.reasoning.trimmed().isEmpty()
      && message.toolCalls.isEmpty() && message.error.isEmpty() && !hasPartText) {
    return;
  }
  auto *view = new AssistantMessage(content_);
  view->onCopy = [this](const QString &text) { emit copyRequested(text); };
  view->onRetry = [this] { emit retryRequested(); };
  view->onContinue = [this](const Message &message) { emit continueRequested(message); };
  view->onOpenChange = [this](const QString &path) { emit openChangeRequested(path); };
  view->onReview = [this](const QString &path) { emit reviewRequested(path); };
  view->onUndo = [this] { emit undoRequested(); };
  view->onOpenSubagent = [this](const QString &childId) { emit openSubagentRequested(childId); };
  view->onOpenFile = [this](const QString &path) { emit fileOpenRequested(path); };
    view->onStopBrowser = [this] { emit stopRequested(); };
  view->setMessage(message);
  layout_->insertWidget(layout_->count() - 1, view);
}

void ThreadView::setSession(const Session &session, const LiveStream *live)
{
  // Signature guard: refreshTask() reaches setSession on many turn events,
  // but often nothing visible changed — rebuilding every message widget
  // (markdown layout + image decodes for the whole history) is pure waste.
  // Hashes lean on QString's cached hash, so this is O(messages) pointer
  // work instead of O(history) widget construction.
  quint64 h = 1469598103934665603ULL;
  const auto mix = [&h](quint64 v) { h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };
  mix(qHash(session.id));
  mix(quint64(session.messages.size()));
  for (const Message &m : session.messages) {
    mix(qHash(m.id));
    mix(qHash(m.role));
    mix(qHash(m.content));
    mix(qHash(m.reasoning));
    mix(qHash(m.error));
    mix(quint64(m.createdAt));
    mix(quint64(m.toolCalls.size()));
    mix(quint64(m.attachments.size()));
    mix(quint64(m.parts.size()));
  }
  if (live) {
    mix(qHash(live->requestId));
    mix(qHash(live->content));
    mix(qHash(live->reasoning));
    mix(quint64(live->outputChars));
    mix(quint64(live->parts.size()));
    mix(quint64(live->toolCalls.size()));
  }
  mix(qHash(timelineDetailMode()));
  const QString signature = session.id + QLatin1Char('|') + QString::number(h, 16);
  if (signature == lastSessionSignature_) return;
  const bool wasLive = !live_.isEmpty();
  const bool cacheEligible = !live && !wasLive && !session.id.isEmpty();
  const memory::Pressure memPressure = memory::pressure();
  const int cacheLimit = qMax(1, memory::sessionCacheLimit());

  // Adaptive cache budget: under Critical pressure drop every cached widget
  // tree (never the one currently on screen) so the foreground chat keeps
  // memory; under lighter pressure trim to the current session limit.
  if (memPressure == memory::Pressure::Critical) {
    for (auto it = sessionCache_.begin(); it != sessionCache_.end(); ++it) {
      if (it.value().content && it.value().content != content_)
        it.value().content->deleteLater();
    }
    sessionCache_.clear();
    sessionCacheOrder_.clear();
  } else {
    while (sessionCacheOrder_.size() > cacheLimit) {
      int evictIdx = 0;
      if (sessionCacheOrder_.at(0) == activeCacheKey_ && sessionCacheOrder_.size() > 1)
        evictIdx = 1;
      const QString evict = sessionCacheOrder_.takeAt(evictIdx);
      auto it = sessionCache_.find(evict);
      if (it != sessionCache_.end()) {
        if (it.value().content && it.value().content != content_)
          it.value().content->deleteLater();
        sessionCache_.erase(it);
      }
    }
  }

  // Save current completed content widget into RAM cache before switching.
  if (!activeCacheKey_.isEmpty() && !wasLive && content_ && layout_ && empty_
      && memPressure != memory::Pressure::Critical
      && memory::canAdmit(8LL * 1024 * 1024, memory::Priority::Background)) {
    if (!sessionCache_.contains(activeCacheKey_)) {
      sessionCache_.insert(activeCacheKey_, {content_, layout_, empty_, lastSessionSignature_});
      sessionCacheOrder_.append(activeCacheKey_);
      while (sessionCacheOrder_.size() > cacheLimit) {
        int evictIdx = 0;
        if (sessionCacheOrder_.at(evictIdx) == session.id && sessionCacheOrder_.size() > 1)
          evictIdx = 1;
        const QString evict = sessionCacheOrder_.takeAt(evictIdx);
        auto it = sessionCache_.find(evict);
        if (it != sessionCache_.end()) {
          if (it.value().content && it.value().content != content_)
            it.value().content->deleteLater();
          sessionCache_.erase(it);
        }
      }
    }
  }

  // Instant RAM cache hit: swap the prebuilt QWidget tree directly (~1ms!).
  if (cacheEligible && sessionCache_.contains(session.id)) {
    const CachedSession &hit = sessionCache_.value(session.id);
    if (hit.signature == signature && hit.content) {
      if (scroll_->widget() != hit.content) {
        scroll_->takeWidget();
        content_ = hit.content;
        layout_ = hit.layout;
        empty_ = hit.empty;
        scroll_->setWidget(content_);
        content_->setAutoFillBackground(false);
        content_->show();
      }
      activeCacheKey_ = session.id;
      lastSessionSignature_ = signature;
      sessionCacheOrder_.removeAll(session.id);
      sessionCacheOrder_.append(session.id);
      updateContentWidth();
      scrollToBottom();
      return;
    } else {
      if (hit.content && hit.content != content_) hit.content->deleteLater();
      sessionCache_.remove(session.id);
      sessionCacheOrder_.removeAll(session.id);
    }
  }

  // Allocate a fresh content host if keeping the previous session cached.
  const bool preserveOld = !activeCacheKey_.isEmpty() && sessionCache_.contains(activeCacheKey_)
      && activeCacheKey_ != session.id && !wasLive;
  if (preserveOld) {
    scroll_->takeWidget();
    content_->hide();
    class ThreadContentWidget : public QWidget {
    public:
      explicit ThreadContentWidget(QWidget *parent = nullptr) : QWidget(parent) {}
      int exactHeight() const
      {
        auto *lay = qobject_cast<QVBoxLayout *>(layout());
        if (!lay) return QWidget::minimumSizeHint().height();
        const QMargins m = lay->contentsMargins();
        const int availW = qMax(0, width() - m.left() - m.right());
        int total = m.top() + m.bottom();
        int visibleCount = 0;
        for (int i = 0; i < lay->count(); ++i) {
          QLayoutItem *item = lay->itemAt(i);
          QWidget *w = item ? item->widget() : nullptr;
          if (!w || w->isHidden()) continue;
          ++visibleCount;
          int ih = (availW > 0 && w->hasHeightForWidth())
              ? w->heightForWidth(availW)
              : w->sizeHint().height();
          ih = qMax(ih, w->minimumHeight());
          total += ih;
        }
        if (visibleCount > 1) total += (visibleCount - 1) * lay->spacing();
        return total;
      }
      QSize minimumSizeHint() const override { return QSize(0, exactHeight()); }
      QSize sizeHint() const override
      {
        return QSize(layout() ? layout()->sizeHint().width() : 0, exactHeight());
      }
    };
    content_ = new ThreadContentWidget;
    layout_ = new QVBoxLayout(content_);
    layout_->setContentsMargins(26, 22, 26, 32);
    layout_->setSpacing(16);
    layout_->addStretch(1);
    empty_ = new QWidget(content_);
    empty_->hide();
    layout_->insertWidget(0, empty_);
    scroll_->setWidget(content_);
    content_->setAutoFillBackground(false);
    content_->installEventFilter(this);
  }

  // Mark this signature active before any nested event loop below: the
  // loader's processEvents() can dispatch a queued refreshTask(), which used
  // to re-enter setSession() and build the whole history twice.
  lastSessionSignature_ = signature;
  activeCacheKey_ = cacheEligible ? session.id : QString();

  // Show Glisse Apple-style loader on first uncached load of large chats.
  const bool showLoader = loader_ && isVisible() && session.messages.size() >= 12;
  QElapsedTimer loaderTimer;
  if (showLoader) {
    loader_->showMessage(QStringLiteral("Loading conversation"));
    loaderTimer.start();
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 8);
  }

  const bool timing = qEnvironmentVariableIsSet("LAZYCODER_DEBUG_TIMING");
  QElapsedTimer phaseTimer;
  if (timing) phaseTimer.start();
  // Build with layout/paint suspended: inserting N message widgets into
  // a live layout re-polishes/re-lays-out per widget (O(N^2)-ish churn
  // on long histories); one activation at the end is enough.
  layout_->setEnabled(false);
  content_->setUpdatesEnabled(false);
  clearMessages();
  if (timing) qWarning() << "setSession clear:" << phaseTimer.elapsed() << "ms";
  for (const Message &message : session.messages) {
    if (timing) phaseTimer.restart();
    if (message.isUser())
      addUserMessage(message);
    else if (message.isAssistant())
      addAssistantMessage(message);
    if (showLoader && loader_ && loaderTimer.elapsed() >= 16) {
      loader_->tick();
      loaderTimer.restart();
    }
    if (timing)
      qWarning() << "setSession add" << message.role << "parts=" << message.parts.size()
                 << "tools=" << message.toolCalls.size() << ":" << phaseTimer.elapsed() << "ms";
  }
  empty_->setVisible(session.messages.isEmpty());
  if (live) {
    auto *view = new AssistantMessage(content_);
    view->onCopy = [this](const QString &text) { emit copyRequested(text); };
    view->onRetry = [this] { emit retryRequested(); };
  view->onContinue = [this](const Message &message) { emit continueRequested(message); };
  view->onOpenChange = [this](const QString &path) { emit openChangeRequested(path); };
  view->onReview = [this](const QString &path) { emit reviewRequested(path); };
  view->onUndo = [this] { emit undoRequested(); };
  view->onOpenSubagent = [this](const QString &childId) { emit openSubagentRequested(childId); };
  view->onOpenFile = [this](const QString &path) { emit fileOpenRequested(path); };
    view->onStopBrowser = [this] { emit stopRequested(); };
    view->setStreaming(*live);
    layout_->insertWidget(layout_->count() - 1, view);
    live_.insert(live->requestId, view);
  }
  layout_->setEnabled(true);
  content_->setUpdatesEnabled(true);
  updateContentWidth();
  scrollToBottom();
  if (showLoader && loader_) loader_->fadeOut(180);
}

void ThreadView::beginAssistant(const QString &requestId, const QString &)
{
  // Idempotent per request: a replayed assistantStarted (resume, engine
  // restart, duplicated signal) must not create a second live bubble - the
  // first would be orphaned in the layout with its spinner still running.
  if (live_.contains(requestId)) return;
  auto *view = new AssistantMessage(content_);
  view->onCopy = [this](const QString &text) { emit copyRequested(text); };
  view->onRetry = [this] { emit retryRequested(); };
  view->onContinue = [this](const Message &message) { emit continueRequested(message); };
  view->onOpenChange = [this](const QString &path) { emit openChangeRequested(path); };
  view->onReview = [this](const QString &path) { emit reviewRequested(path); };
  view->onUndo = [this] { emit undoRequested(); };
  view->onOpenSubagent = [this](const QString &childId) { emit openSubagentRequested(childId); };
  view->onOpenFile = [this](const QString &path) { emit fileOpenRequested(path); };
    view->onStopBrowser = [this] { emit stopRequested(); };
  view->begin();
  layout_->insertWidget(layout_->count() - 1, view);
  live_.insert(requestId, view);
  empty_->hide();
  scrollToBottom();
}

ThreadView::AssistantMessage *ThreadView::liveMessage(const QString &requestId)
{
  return live_.value(requestId, nullptr);
}

bool ThreadView::hasLiveAssistant(const QString &requestId) const
{
  return live_.contains(requestId);
}

void ThreadView::appendText(const QString &requestId, const QString &delta)
{
  if (auto *view = liveMessage(requestId)) view->appendText(delta);
}

void ThreadView::appendReasoning(const QString &requestId, const QString &delta)
{
  if (auto *view = liveMessage(requestId)) view->appendReasoning(delta);
}

void ThreadView::toolStarted(const QString &requestId, const ToolCall &call)
{
  if (auto *view = liveMessage(requestId)) view->toolStarted(call);
}

void ThreadView::toolFinished(const QString &requestId, const ToolCall &call)
{
  if (auto *view = liveMessage(requestId)) view->toolUpdated(call);
}

void ThreadView::toolOutput(const QString &requestId, const QString &callId, const QString &chunk)
{
  if (auto *view = liveMessage(requestId)) view->toolOutput(callId, chunk);
}

void ThreadView::retryStatus(const QString &requestId, int attempt, const QString &message, qint64 delayMs)
{
  if (auto *view = liveMessage(requestId)) view->retryStatus(attempt, message, delayMs);
}

void ThreadView::rateLimitStatus(const QString &requestId, qint64 resetAtMs, const QString &message)
{
  if (auto *view = liveMessage(requestId)) view->rateLimitWaiting(resetAtMs, message);
}

void ThreadView::finishAssistant(const QString &requestId)
{
  if (auto *view = liveMessage(requestId)) view->finish();
  live_.remove(requestId);
}

void ThreadView::failAssistant(const QString &requestId, const QString &message)
{
  if (auto *view = liveMessage(requestId)) view->fail(message);
  live_.remove(requestId);
}

void ThreadView::appendUserMessage(const Message &message)
{
  empty_->hide();
  addUserMessage(message);
  scrollToBottom();
}

bool ThreadView::scrollToToolCall(const QString &toolCallId)
{
  if (toolCallId.isEmpty()) return false;
  for (QWidget *widget : findChildren<QWidget *>()) {
    if (widget->property("toolCallId").toString() == toolCallId) {
      if (scroll_) scroll_->ensureWidgetVisible(widget, 0, widget->height() / 2);
      return true;
    }
  }
  return false;
}

void ThreadView::scrollToBottom()
{
  stickToBottom_ = true;
  if (scroll_) scroll_->stopSmoothScroll();
  QTimer::singleShot(0, this, [this] {
    if (scroll_) {
      scroll_->stopSmoothScroll();
      scroll_->verticalScrollBar()->setValue(scroll_->verticalScrollBar()->maximum());
    }
  });
}

void ThreadView::holdScrollPosition()
{
  stickToBottom_ = false;
}

} // namespace lazycoder


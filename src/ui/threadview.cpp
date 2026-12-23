#include "ui/threadview.h"

#include "agent/swarm.h"
#include "agent/tools.h"
#include "ui/icons.h"
#include "core/diff.h"
#include "core/tokens.h"
#include "ui/markdown.h"
#include "ui/widgets.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QDesktopServices>
#include <QClipboard>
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

QString formatDuration(qint64 milliseconds)
{
  const qint64 total = (qMax<qint64>(0, milliseconds) + 500) / 1000;
  const qint64 hours = total / 3600;
  const qint64 minutes = (total % 3600) / 60;
  const qint64 seconds = total % 60;
  if (hours) return QStringLiteral("%1h %2m").arg(hours).arg(minutes);
  if (minutes) return QStringLiteral("%1m %2s").arg(minutes).arg(seconds);
  return QStringLiteral("%1s").arg(seconds);
}

// thread.js workedLine: a check glyph then "Worked for 4s" above the content.
class WorkedLine : public QWidget {
public:
  explicit WorkedLine(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(20);
    label_ = new QLabel(this);
    label_->setFont(uiFont(12, QFont::Medium));
    QPalette palette;
    palette.setColor(QPalette::WindowText, theme().textTertiary);
    label_->setPalette(palette);
    label_->move(24, 0);
    label_->setFixedHeight(20);
    hide();
  }

  void setElapsed(qint64 milliseconds)
  {
    label_->setText(QStringLiteral("Worked for ") + formatDuration(milliseconds));
    label_->adjustSize();
    setVisible(milliseconds >= 1000);
  }

protected:
  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
    label_->setFixedWidth(width() - 24);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    paintIcon(painter, QStringLiteral("check"), QRectF(3, 3, 14, 14),
              theme().accent, 2.0);
  }

private:
  QLabel *label_ = nullptr;
};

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
    document()->setDocumentMargin(0);
    viewport()->setAutoFillBackground(false);
    QPalette palette = this->palette();
    palette.setColor(QPalette::Base, Qt::transparent);
    palette.setColor(QPalette::Text, theme().textPrimary);
    setPalette(palette);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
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

  void hideEvent(QHideEvent *event) override
  {
    resizeTimer_.stop();
    QTextEdit::hideEvent(event);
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
    hasFence_ = containsFenceLine(text_);
    const int w = qMax(80, viewport()->width());
    const bool cacheable = text_.size() > 512;
    quint64 key = 0;
    if (cacheable) {
      key = qHash(text_) ^ (quint64(uint(w)) << 1) ^ qHash(theme().name);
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
    doc->setTextWidth(w);
    MarkdownRenderer renderer(theme());
    renderer.render(doc, text_);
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
  CompactionCard(const Message &message, QWidget *parent) : QWidget(parent)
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
    auto *metaLabel = new QLabel(
        (removed > 0 ? QStringLiteral("%1 earlier messages").arg(removed)
                     : QStringLiteral("Earlier messages"))
        + (summarized ? QStringLiteral(" summarized") : QStringLiteral(" removed")), head);
    metaLabel->setFont(uiFont(10));
    QPalette metaPalette;
    metaPalette.setColor(QPalette::WindowText, theme().textMuted);
    metaLabel->setPalette(metaPalette);
    headLayout->addWidget(metaLabel, 0, Qt::AlignRight);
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
    } else {
      auto *empty = new QLabel(QStringLiteral("Earlier messages were removed to free context."), this);
      empty->setFont(uiFont(10.5));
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
    painter.setPen(QPen(theme().borderTertiary, 1));
    painter.setBrush(theme().bgSubtle);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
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

// Chip tone per tool family for finished-row icon tiles: edits and
// subagents read primary, commands/web read info, failures danger.
ChipTone chipToneForTool(const ToolCall &call, bool failed)
{
  if (failed) return ChipTone::Danger;
  switch (toolActionKind(call.name)) {
    case ToolAction::Edit:
    case ToolAction::Subagent:
      return ChipTone::Primary;
    case ToolAction::Command:
    case ToolAction::WebSearch:
    case ToolAction::Browser:
      return ChipTone::Info;
    default:
      return ChipTone::Muted;
  }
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
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.bgHover);
      painter.drawRoundedRect(rect(), 5, 5);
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
    if (style_ == Continue) {
      painter.setPen(QPen(t.alpha(t.primary, 0.35), 1));
      painter.setBrush(underMouse() ? t.alpha(t.primary, 0.26) : t.primarySoft);
      painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
      painter.setPen(underMouse() ? t.textPrimary : t.accent);
    } else {
      painter.setPen(QPen(t.border, 1));
      painter.setBrush(underMouse() ? (t.dark ? t.fillSecondary : t.bgActive)
                                    : (t.dark ? t.alpha(t.fillSecondary, 0.35) : t.alpha(t.bgMuted, 0.75)));
      painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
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
    painter.setPen(Qt::NoPen);
    painter.setBrush(bg_);
    painter.drawRoundedRect(rect(), radius_, radius_);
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
  if (size.isValid() && (size.width() > maxDim || size.height() > maxDim)) {
    const QSize scaled = size.scaled(maxDim, maxDim, Qt::KeepAspectRatio);
    if (scaled.isValid() && scaled != size) reader.setScaledSize(scaled);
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

class ToolDiffHighlighter : public QSyntaxHighlighter {
public:
  explicit ToolDiffHighlighter(QTextDocument *document) : QSyntaxHighlighter(document) {}

protected:
  void highlightBlock(const QString &text) override
  {
    const Theme &t = theme();
    QTextCharFormat format;
    if (text.startsWith(QStringLiteral("+++")) || text.startsWith(QStringLiteral("---"))
        || text.startsWith(QLatin1Char('@'))) {
      format.setForeground(t.textTertiary);
    } else if (text.startsWith(QLatin1Char('+'))) {
      format.setForeground(t.textPrimary);
      format.setBackground(t.alpha(t.success, 0.12));
    } else if (text.startsWith(QLatin1Char('-'))) {
      format.setForeground(t.textPrimary);
      format.setBackground(t.alpha(t.danger, 0.12));
    } else {
      format.setForeground(t.textSecondary);
    }
    setFormat(0, int(text.size()), format);
  }
};

// Pixel height of a QPlainTextEdit's content. document()->size().height()
// cannot be used here: QPlainTextDocumentLayout reports the *line count*
// as the height, which sized every body to a few dozen pixels.
int plainTextContentHeight(const QPlainTextEdit *edit)
{
  const QFontMetricsF metrics(edit->font());
  const qreal lineH = qMax<qreal>(1, metrics.lineSpacing());
  const int width = qMax(1, edit->viewport()->width());
  int visualLines = 0;
  for (QTextBlock block = edit->document()->begin(); block.isValid(); block = block.next()) {
    const qreal blockW = metrics.horizontalAdvance(block.text());
    visualLines += qMax(1, int(qCeil(blockW / width)));
  }
  return int(qCeil(visualLines * lineH));
}

// JSON syntax tint for the Arguments body: keys violet, strings green,
// numbers amber, punctuation muted.
class JsonHighlighter : public QSyntaxHighlighter {
public:
  explicit JsonHighlighter(QTextDocument *document) : QSyntaxHighlighter(document) {}

protected:
  void highlightBlock(const QString &text) override
  {
    const Theme &t = theme();
    static const QRegularExpression token(
        QStringLiteral("\"[^\"\\\\]*(?:\\\\.[^\"\\\\]*)*\"\\s*:|\"[^\"\\\\]*(?:\\\\.[^\"\\\\]*)*\"|-?\\d+(?:\\.\\d+)?(?:[eE][+-]?\\d+)?|\\b(?:true|false|null)\\b|[{}\\[\\]:,]"));
    for (auto it = token.globalMatch(text); it.hasNext();) {
      const QRegularExpressionMatch match = it.next();
      const QString tokenText = match.captured();
      QTextCharFormat format;
      if (tokenText.endsWith(QLatin1Char(':'))) {
        format.setForeground(t.accent);
        format.setFontWeight(QFont::DemiBold);
      } else if (tokenText.startsWith(QLatin1Char('"'))) {
        format.setForeground(t.success);
      } else if (tokenText.startsWith(QLatin1Char('t')) || tokenText.startsWith(QLatin1Char('f'))
                 || tokenText.startsWith(QLatin1Char('n'))) {
        format.setForeground(t.warning);
      } else if ((!tokenText.isEmpty() && tokenText.at(0).isDigit()) || tokenText.startsWith(QLatin1Char('-'))) {
        format.setForeground(t.warning);
      } else {
        format.setForeground(t.textTertiary);
      }
      setFormat(int(match.capturedStart()), int(match.capturedLength()), format);
    }
  }
};

// Read-only mono view for diff/details bodies, capped height.
class ToolBodyView : public QPlainTextEdit {
public:
  // mode: 0 plain, 1 diff tinting, 2 JSON tinting.
  explicit ToolBodyView(int mode, QWidget *parent = nullptr) : QPlainTextEdit(parent)
  {
    setReadOnly(true);
    setFrameShape(QFrame::NoFrame);
    setFont(codeFont(11));
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
    viewport()->setAutoFillBackground(false);
    QPalette palette = this->palette();
    palette.setColor(QPalette::Base, Qt::transparent);
    palette.setColor(QPalette::Text, theme().textSecondary);
    palette.setColor(QPalette::Highlight, theme().selection);
    palette.setColor(QPalette::HighlightedText, theme().textPrimary);
    setPalette(palette);
    if (mode == 1) new ToolDiffHighlighter(document());
    else if (mode == 2) new JsonHighlighter(document());
  }

  void setMaxHeight(int maxHeight) { maxHeight_ = maxHeight; }

  void setLines(const QStringList &lines)
  {
    setPlainText(lines.join(QLatin1Char('\n')));
    applyContentHeight();
  }

protected:
  void resizeEvent(QResizeEvent *event) override
  {
    QPlainTextEdit::resizeEvent(event);
    // Wrapped-line count depends on width; recompute once width settles.
    if (event->size().width() != lastWidth_) applyContentHeight();
  }

private:
  void applyContentHeight()
  {
    lastWidth_ = width();
    const int docH = plainTextContentHeight(this) + 10;
    const int target = qBound(24, docH, maxHeight_); // T3 expanded body max-h-64 unless uncapped
    if (target != height()) setFixedHeight(target);
  }

  int maxHeight_ = 256;
  int lastWidth_ = -1;
};

// Terminal prompt lines for a command call: optional `cd` line plus the
// `$ command` line. Empty when the call is not a shell tool.
QString commandPromptText(const ToolCall &call)
{
  if (toolActionKind(call.name) != ToolAction::Command) return {};
  const QString command = call.input.value(QStringLiteral("command")).toString().trimmed();
  if (command.isEmpty()) return {};
  QString cwd = call.input.value(QStringLiteral("workdir")).toString().trimmed();
  if (cwd.isEmpty()) cwd = call.input.value(QStringLiteral("cwd")).toString().trimmed();
  QString text;
  if (!cwd.isEmpty()) text = QStringLiteral("$ cd ") + cwd + QLatin1Char('\n');
  text += QStringLiteral("$ ") + command;
  return text;
}

// Terminal window dots (red/yellow/green) for the command panel header.
class TrafficDots : public QWidget {
public:
  explicit TrafficDots(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedSize(36, 10);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QColor colors[3] = {t.alpha(t.danger, 0.85), t.alpha(t.warning, 0.85),
                              t.alpha(t.success, 0.85)};
    for (int i = 0; i < 3; ++i) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(colors[i]);
      painter.drawEllipse(QRectF(2 + i * 12, 2, 6, 6));
    }
  }
};

// Terminal-style inset panel for command output: chrome header (dots,
// status, copy), prompt line over the output body on a dark inset, with a
// status accent bar on the left edge (violet running, green done, red failed).
class TerminalPanel : public QWidget {
public:
  explicit TerminalPanel(bool failed, QWidget *parent = nullptr)
      : QWidget(parent), failed_(failed)
  {
    setAutoFillBackground(false);
    repaintOnThemeChange(this);
  }

  void setAccent(const QColor &color)
  {
    accent_ = color;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setBrush(t.codeBg);
    painter.setPen(QPen(failed_ ? t.alpha(t.danger, 0.55) : t.borderTertiary, 1));
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
    if (accent_.isValid()) {
      painter.save();
      QPainterPath clip;
      clip.addRoundedRect(QRectF(rect()), 9, 9);
      painter.setClipPath(clip);
      painter.setPen(Qt::NoPen);
      painter.setBrush(accent_);
      painter.drawRoundedRect(QRectF(0, 6, 3, height() - 12), 1.5, 1.5);
      painter.restore();
    }
  }

private:
  bool failed_ = false;
  QColor accent_;
};

// Plain inset card behind Arguments/Output detail bodies.
class DetailPanel : public QWidget {
public:
  explicit DetailPanel(QWidget *parent = nullptr) : QWidget(parent)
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
    painter.setBrush(t.codeBg);
    painter.setPen(QPen(t.borderTertiary, 1));
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
  }
};




// ---------------------------------------------------------------- final rows
// T3 finished work rows (TimelineWorkEntryRow): one flat 24px row per tool -
// a single muted icon slot (no status check/spinner slot), one sentence
// label, trailing failed X and chevron - with the diff / details bodies
// flattened underneath at the 28px details indent. No card fills.
class ToolCardFinal : public QWidget {
public:
  ToolCardFinal(const ToolCall &call, QWidget *parent = nullptr) : QWidget(parent)
  {
    setProperty("toolCallId", call.id); // background bar openBackground target
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    const bool failed = toolCallFailed(call);
    subagentSessionId_ = isSwarmSpawnToolName(call.name)
                             ? call.extra.value(QStringLiteral("subagentSessionId")).toString()
                             : QString();
    openPath_ = toolTargetPath(call);

    head_ = new QWidget(this);
    head_->installEventFilter(this);
    auto *headLayout = new QHBoxLayout(head_);
    headLayout->setContentsMargins(4, 3, 4, 3);
    headLayout->setSpacing(8);

    auto *kindChip = new IconChip(toolKindIcon(call.name), chipToneForTool(call, failed), 24, head_);
    headLayout->addWidget(kindChip, 0, Qt::AlignVCenter);

    labelFull_ = toolWorkLabel(call);
    label_ = makeTextLabel(labelFull_, 13, theme().textPrimary, head_, QFont::Medium);
    label_->setAttribute(Qt::WA_TransparentForMouseEvents);
    label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    label_->setToolTip(labelFull_);
    label_->installEventFilter(this);
    headLayout->addWidget(label_, 1, Qt::AlignVCenter);

    if (failed) {
      auto *x = new QLabel(head_);
      x->setPixmap(iconPixmap(QStringLiteral("close"), 12, theme().alpha(theme().danger, 0.4),
                              devicePixelRatioF(), 1.9));
      x->setFixedSize(16, 16);
      x->setAlignment(Qt::AlignCenter);
      headLayout->addWidget(x, 0, Qt::AlignVCenter);
    }
    chevron_ = new QLabel(head_);
    chevron_->setPixmap(iconPixmap(QStringLiteral("chevron-right"), 12,
                                   theme().alpha(theme().textMuted, 0.7), devicePixelRatioF(), 1.9));
    chevron_->setFixedSize(16, 16);
    chevron_->setAlignment(Qt::AlignCenter);
    chevron_->hide();
    headLayout->addWidget(chevron_, 0, Qt::AlignVCenter);
    layout->addWidget(head_);

    // Diff panel (flat: summary row + mono body, no card box).
    const QJsonObject diff = call.extra.value(QStringLiteral("diff")).toObject();
    const QString before = diff.value(QStringLiteral("before")).toString();
    const QString after = diff.value(QStringLiteral("after")).toString();
    if (!diff.isEmpty() && (!before.isEmpty() || !after.isEmpty())) {
      auto *section = new QWidget(this);
      auto *sectionLayout = new QVBoxLayout(section);
      sectionLayout->setContentsMargins(36, 2, 0, 0);
      sectionLayout->setSpacing(0);
      const QPair<int, int> stats = diffStats(before, after);
      auto *summary = new QPushButton(section);
      summary->setFlat(true);
      summary->setCursor(Qt::PointingHandCursor);
      summary->setLayoutDirection(Qt::LeftToRight);
      auto *summaryLayout = new QHBoxLayout(summary);
      summaryLayout->setContentsMargins(0, 4, 4, 4);
      summaryLayout->setSpacing(6);
      auto *diffIcon = new QLabel(summary);
      diffIcon->setPixmap(iconPixmap(QStringLiteral("diff"), 11, theme().textTertiary, devicePixelRatioF()));
      summaryLayout->addWidget(diffIcon);
      auto *pathLabel = makeTextLabel(diff.value(QStringLiteral("path")).toString(QStringLiteral("file")),
                                      10.5, theme().textSecondary, summary);
      pathLabel->setFont(codeFont(10.5));
      pathLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      summaryLayout->addWidget(pathLabel, 1);
      summaryLayout->addWidget(makeStatChip(QStringLiteral("+%1").arg(stats.first),
                                            theme().success, theme().alpha(theme().success, 0.14), summary));
      summaryLayout->addWidget(makeStatChip(QStringLiteral("-%1").arg(stats.second),
                                            theme().danger, theme().alpha(theme().danger, 0.14), summary));
      sectionLayout->addWidget(summary);
      // Lazy: the unified diff + body view are built on first expand
      // (togglePanels) — most cards are never expanded, and computing
      // diffs for every edit card dominated session-switch time.
      layout->addWidget(section);
      diffSection_ = section;
      diffBefore_ = before;
      diffAfter_ = after;
      connect(summary, &QPushButton::clicked, this, [this] { togglePanels(); });
    }

    // Details body (Arguments + Output) at the same indent, toggled by the
    // head row itself - no separate "Details" sub-toggle row (T3 expands
    // the row straight into its body).
    const QString argsText = call.input.isEmpty()
        ? QString()
        : QString::fromUtf8(QJsonDocument(call.input).toJson(QJsonDocument::Indented)).left(4000);
    const QString outputText =
        (call.name == QStringLiteral("AskUserQuestion") || call.name == QStringLiteral("question"))
            ? formatUserQuestions(call.input, call.output).left(5000)
            : call.output.left(5000);
    if (!argsText.isEmpty() || !outputText.isEmpty()) {
      auto *section = new QWidget(this);
      auto *sectionLayout = new QVBoxLayout(section);
      sectionLayout->setContentsMargins(36, 0, 0, 0);
      sectionLayout->setSpacing(0);
      auto *bodyHost = new QWidget(section);
      auto *bodyLayout = new QVBoxLayout(bodyHost);
      bodyLayout->setContentsMargins(0, 0, 0, 0);
      bodyLayout->setSpacing(2);
      // Lazy details: panels/bodies are built on first expand (see
      // togglePanels); only the empty containers exist until then.
      buildDetails_ = [this, bodyLayout, bodyHost, argsText, outputText, call, failed] {
      const auto addDetail = [&bodyLayout, bodyHost, &call](const QString &label, const QString &text, int mode) {
        bodyLayout->addWidget(makeTextLabel(label.toUpper(), 10, theme().textTertiary, bodyHost, QFont::DemiBold));
        auto *panel = new DetailPanel(bodyHost);
        auto *panelLayout = new QVBoxLayout(panel);
        panelLayout->setContentsMargins(8, 6, 8, 6);
        panelLayout->setSpacing(0);
        auto *view = new ToolBodyView(mode, panel);
        // Command output shows in full; other bodies keep the 256px cap.
        if (toolActionKind(call.name) == ToolAction::Command) view->setMaxHeight(100000);
        view->setLines(text.split(QLatin1Char('\n')));
        panelLayout->addWidget(view);
        bodyLayout->addWidget(panel);
      };
      const QString promptText = commandPromptText(call);
      if (!promptText.isEmpty()) {
        // Command calls render as a terminal panel (prompt + output)
        // instead of Arguments/Output dumps.
        auto *panel = new TerminalPanel(failed, bodyHost);
        const bool running = call.status == QStringLiteral("running");
        panel->setAccent(running ? theme().primary : (failed ? theme().danger : theme().success));
        auto *panelLayout = new QVBoxLayout(panel);
        panelLayout->setContentsMargins(14, 10, 12, 10);
        panelLayout->setSpacing(6);

        // Chrome header: window dots, title, status chip, copy action.
        auto *headRow = new QWidget(panel);
        auto *headLayout = new QHBoxLayout(headRow);
        headLayout->setContentsMargins(0, 0, 0, 0);
        headLayout->setSpacing(8);
        headLayout->addWidget(new TrafficDots(headRow), 0, Qt::AlignVCenter);
        headLayout->addWidget(makeTextLabel(QStringLiteral("Terminal"), 10, theme().textTertiary,
                                            headRow, QFont::DemiBold), 0, Qt::AlignVCenter);
        headLayout->addStretch(1);
        QString statusText = running ? QStringLiteral("Running") : QStringLiteral("Done");
        QColor statusColor = running ? theme().primary : theme().success;
        if (failed) {
          statusText = QStringLiteral("Failed");
          statusColor = theme().danger;
        }
        bool hasExitCode = false;
        int code = 0;
        if (call.extra.contains(QStringLiteral("exitCode"))) {
          code = call.extra.value(QStringLiteral("exitCode")).toInt();
          hasExitCode = true;
        } else {
          static const QRegularExpression exitRe(QStringLiteral("(?:\\[exit\\s+|exit=)(\\d+)"));
          auto exitMatch = exitRe.globalMatch(outputText);
          QRegularExpressionMatch lastExit;
          while (exitMatch.hasNext()) lastExit = exitMatch.next();
          if (lastExit.hasMatch()) {
            code = lastExit.captured(1).toInt();
            hasExitCode = true;
          }
        }
        if (!running && hasExitCode) {
          statusText = QStringLiteral("Exit %1").arg(code);
          statusColor = code == 0 ? theme().success : theme().danger;
        }
        headLayout->addWidget(makeStatChip(statusText, statusColor,
                                           theme().alpha(statusColor, 0.15), headRow), 0, Qt::AlignVCenter);
        auto *copyButton = new IconButton(QStringLiteral("copy"), 12, headRow);
        copyButton->setFixedSize(22, 22);
        copyButton->setRadius(6);
        copyButton->setToolTip(QStringLiteral("Copy command and output"));
        connect(copyButton, &QAbstractButton::clicked, panel, [copyButton, promptText, outputText] {
          const QString text = outputText.isEmpty() ? promptText : promptText + QLatin1Char('\n') + outputText;
          QGuiApplication::clipboard()->setText(text);
          copyButton->setIconName(QStringLiteral("check"));
          QTimer::singleShot(1200, copyButton, [copyButton] {
            copyButton->setIconName(QStringLiteral("copy"));
          });
        });
        headLayout->addWidget(copyButton, 0, Qt::AlignVCenter);
        panelLayout->addWidget(headRow);

        // Prompt lines: optional muted `cd` line, then the command itself.
        const QStringList promptLines = promptText.split(QLatin1Char('\n'));
        QString commandText = promptText;
        if (promptLines.size() > 1 && promptLines.first().startsWith(QStringLiteral("$ cd"))) {
          auto *cdLine = makeTextLabel(promptLines.first(), 11, theme().textTertiary, panel);
          cdLine->setFont(codeFont(11));
          cdLine->setTextInteractionFlags(Qt::TextSelectableByMouse);
          panelLayout->addWidget(cdLine);
          commandText = promptLines.mid(1).join(QLatin1Char('\n'));
        }
        auto *prompt = makeTextLabel(commandText, 11.5, theme().textPrimary, panel, QFont::DemiBold);
        prompt->setFont(codeFont(11.5));
        prompt->setWordWrap(true);
        prompt->setTextInteractionFlags(Qt::TextSelectableByMouse);
        prompt->setToolTip(promptText);
        panelLayout->addWidget(prompt);

        auto *view = new ToolBodyView(0, panel);
        view->setMaxHeight(100000); // command output shows in full
        view->setLines(outputText.split(QLatin1Char('\n')));
        panelLayout->addWidget(view);
        bodyLayout->addWidget(panel);
      } else {
        if (!argsText.isEmpty()) addDetail(QStringLiteral("Arguments"), argsText, 2);
        if (!outputText.isEmpty()) addDetail(QStringLiteral("Output"), outputText, 0);
      }
      };
      bodyHost->hide();
      sectionLayout->addWidget(bodyHost);
      layout->addWidget(section);
      detailsBody_ = bodyHost;
    }

    // Subagent rows open the child thread (T3) instead of expanding.
    const bool expandable =
        subagentSessionId_.isEmpty() && (diffSection_ || detailsBody_);
    if (expandable || !subagentSessionId_.isEmpty()) applyHoverWash(head_, 8);
    chevron_->setVisible(expandable);
    head_->setCursor(expandable || !subagentSessionId_.isEmpty() ? Qt::PointingHandCursor
                                                                 : Qt::ArrowCursor);
  }

protected:
  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
    if (label_ && label_->width() > 0) {
      label_->setText(QFontMetrics(label_->font()).elidedText(labelFull_, Qt::ElideRight, label_->width()));
    }
  }

  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (watched == label_ && event->type() == QEvent::Resize && label_->width() > 0) {
      label_->setText(QFontMetrics(label_->font()).elidedText(labelFull_, Qt::ElideRight, label_->width()));
    }
    if (watched == head_ && event->type() == QEvent::MouseButtonDblClick && !openPath_.isEmpty()) {
      for (QWidget *ancestor = parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
        if (auto *threadView = qobject_cast<ThreadView *>(ancestor)) {
          emit threadView->fileOpenRequested(openPath_);
          return true;
        }
      }
    }
    if (watched == head_ && event->type() == QEvent::MouseButtonPress) {
      if (!subagentSessionId_.isEmpty()) {
        for (QWidget *ancestor = parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
          if (auto *threadView = qobject_cast<ThreadView *>(ancestor)) {
            emit threadView->openSubagentRequested(subagentSessionId_);
            break;
          }
        }
        return true;
      }
      togglePanels();
      return true;
    }
    return QWidget::eventFilter(watched, event);
  }

private:
  void ensureDiffBuilt()
  {
    if (diffBody_ || !diffSection_)
      return;
    auto *body = new ToolBodyView(1, diffSection_);
    QStringList lines = unifiedDiff(diffBefore_, diffAfter_, 2);
    if (lines.size() > 60)
      lines = lines.mid(0, 60);
    body->setLines(lines);
    body->hide();
    if (auto *sectionLayout = qobject_cast<QVBoxLayout *>(diffSection_->layout()))
      sectionLayout->addWidget(body);
    diffBody_ = body;
  }

  void ensureDetailsBuilt()
  {
    if (!buildDetails_)
      return;
    auto build = std::move(buildDetails_);
    buildDetails_ = nullptr;
    build();
  }

  void togglePanels()
  {
    if (!diffSection_ && !detailsBody_) return;
    holdScrollAnchor(this);
    const bool anyClosed = (diffSection_ && (!diffBody_ || diffBody_->isHidden()))
        || (detailsBody_ && detailsBody_->isHidden());
    const bool next = anyClosed;
    if (next) {
      ensureDiffBuilt();
      ensureDetailsBuilt();
    }
    if (diffBody_) diffBody_->setVisible(next);
    if (detailsBody_) detailsBody_->setVisible(next);
    chevron_->setPixmap(iconPixmap(next ? QStringLiteral("chevron-down") : QStringLiteral("chevron-right"),
                                   12, theme().alpha(theme().textMuted, 0.7), devicePixelRatioF(), 1.9));
    updateGeometry();
  }

  QWidget *head_ = nullptr;
  QLabel *label_ = nullptr;
  QLabel *chevron_ = nullptr;
  QString labelFull_;
  QString subagentSessionId_;
  QString openPath_;
  QWidget *diffSection_ = nullptr;
  ToolBodyView *diffBody_ = nullptr;
  QString diffBefore_;
  QString diffAfter_;
  QWidget *detailsBody_ = nullptr;
  std::function<void()> buildDetails_;
};

// T3 reasoning entry row: brain icon + flattened preview line when
// collapsed; expanding swaps the label to "Thought" and shows the full
// markdown trace indented 28px (no border rail, no italic restyle).
class ReasoningBlockFinal : public QWidget {
public:
  ReasoningBlockFinal(const QString &text, QWidget *parent = nullptr) : QWidget(parent), text_(text)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    head_ = new QWidget(this);
    head_->installEventFilter(this);
    applyHoverWash(head_, 8);
    auto *headLayout = new QHBoxLayout(head_);
    headLayout->setContentsMargins(4, 3, 4, 3);
    headLayout->setSpacing(8);
    auto *kindChip = new IconChip(QStringLiteral("brain"), ChipTone::Primary, 24, head_);
    headLayout->addWidget(kindChip, 0, Qt::AlignVCenter);
    label_ = makeTextLabel(previewText(), 13, theme().textSecondary, head_, QFont::Medium);
    label_->setAttribute(Qt::WA_TransparentForMouseEvents);
    label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    label_->installEventFilter(this);
    headLayout->addWidget(label_, 1, Qt::AlignVCenter);
    chevron_ = new QLabel(head_);
    chevron_->setPixmap(iconPixmap(QStringLiteral("chevron-right"), 12,
                                   theme().alpha(theme().textMuted, 0.7), devicePixelRatioF(), 1.9));
    chevron_->setFixedSize(16, 16);
    chevron_->setAlignment(Qt::AlignCenter);
    chevron_->setVisible(!text_.trimmed().isEmpty());
    headLayout->addWidget(chevron_, 0, Qt::AlignVCenter);
    head_->setCursor(text_.trimmed().isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
    layout->addWidget(head_);

    body_ = new QWidget(this);
    auto *bodyLayout = new QHBoxLayout(body_);
    bodyLayout->setContentsMargins(36, 2, 2, 6);
    bodyLayout->setSpacing(0);
    view_ = new MarkdownView(body_);
    view_->setPalette(paletteWithText(theme().textSecondary));
    view_->setMarkdown(text_);
    bodyLayout->addWidget(view_, 1);
    body_->hide();
    layout->addWidget(body_);
  }

protected:
  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
    refreshLabel();
  }

  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (watched == label_ && event->type() == QEvent::Resize) {
      refreshLabel();
    }
    if (watched == head_ && event->type() == QEvent::MouseButtonPress) {
      if (text_.trimmed().isEmpty()) return true;
      holdScrollAnchor(this);
      open_ = !open_;
      body_->setVisible(open_);
      chevron_->setPixmap(iconPixmap(open_ ? QStringLiteral("chevron-down") : QStringLiteral("chevron-right"),
                                     12, theme().alpha(theme().textMuted, 0.7), devicePixelRatioF(), 1.9));
      refreshLabel();
      updateGeometry();
      return true;
    }
    return QWidget::eventFilter(watched, event);
  }

private:
  QString previewText() const
  {
    const QString preview = thoughtPreviewLine(text_);
    return preview.isEmpty() ? QStringLiteral("Thought") : preview;
  }

  void refreshLabel()
  {
    if (!label_) return;
    const QString full = open_ ? QStringLiteral("Thought") : previewText();
    const int w = label_->width();
    label_->setText(w > 0 ? QFontMetrics(label_->font()).elidedText(full, Qt::ElideRight, w) : full);
  }

  static QPalette paletteWithText(const QColor &color)
  {
    QPalette palette;
    palette.setColor(QPalette::Text, color);
    palette.setColor(QPalette::WindowText, color);
    return palette;
  }

  QWidget *head_ = nullptr;
  QWidget *body_ = nullptr;
  MarkdownView *view_ = nullptr;
  QLabel *label_ = nullptr;
  QLabel *chevron_ = nullptr;
  QString text_;
  bool open_ = false;
};

// One entry of a finished work run: a reasoning trace or a single tool call.
struct WorkRowFinal {
  bool reasoning = false;
  QString text;
  ToolCall tool;
};

// T3 finished work group (work-toggle row): consecutive reasoning/tool
// entries with no assistant text between them fold behind one summary
// toggle - summary icon + sentence ("Read 2 files and ran 1 command",
// "Thought (\u00D7N)" for reasoning-only) - collapsed by default, open when
// a call failed so the failure stays visible. Expanding reveals the
// individual flat rows, each expandable as usual. A run of one entry
// renders as a plain row with no head (see AssistantMessage::setMessage).
class WorkGroupFinal : public QWidget {
public:
  WorkGroupFinal(const QVector<WorkRowFinal> &rows, QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    QVector<ToolCall> tools;
    int reasoningCount = 0;
    bool hasFailure = false;
    for (const WorkRowFinal &row : rows) {
      if (row.reasoning) {
        ++reasoningCount;
      } else {
        tools.append(row.tool);
        hasFailure = hasFailure || toolCallFailed(row.tool);
      }
    }
    open_ = hasFailure;

    QString summary;
    QString icon;
    if (!tools.isEmpty()) {
      summary = toolGroupSummary(tools, &hasFailure);
      icon = toolGroupSummaryIcon(tools);
    } else {
      summary = reasoningCount == 1
          ? QStringLiteral("Thought")
          : QStringLiteral("Thought (\u00D7%1)").arg(reasoningCount);
      icon = QStringLiteral("brain");
    }

    head_ = new QWidget(this);
    head_->setCursor(Qt::PointingHandCursor);
    head_->installEventFilter(this);
    applyHoverWash(head_, 8);
    auto *headLayout = new QHBoxLayout(head_);
    headLayout->setContentsMargins(4, 3, 4, 3);
    headLayout->setSpacing(8);
    const ChipTone tone = hasFailure ? ChipTone::Danger
                                     : (!tools.isEmpty() ? chipToneForTool(tools.first(), false)
                                                         : ChipTone::Primary);
    auto *kindChip = new IconChip(icon, tone, 24, head_);
    headLayout->addWidget(kindChip, 0, Qt::AlignVCenter);
    labelFull_ = summary;
    label_ = makeTextLabel(summary, 13, theme().textPrimary, head_, QFont::Medium);
    label_->setAttribute(Qt::WA_TransparentForMouseEvents);
    label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    label_->setToolTip(summary);
    label_->installEventFilter(this);
    headLayout->addWidget(label_, 1, Qt::AlignVCenter);
    if (hasFailure) {
      auto *x = new QLabel(head_);
      x->setPixmap(iconPixmap(QStringLiteral("close"), 12, theme().alpha(theme().danger, 0.4),
                              devicePixelRatioF(), 1.9));
      x->setFixedSize(16, 16);
      x->setAlignment(Qt::AlignCenter);
      headLayout->addWidget(x, 0, Qt::AlignVCenter);
    }
    chevron_ = new QLabel(head_);
    chevron_->setPixmap(iconPixmap(open_ ? QStringLiteral("chevron-down") : QStringLiteral("chevron-right"),
                                   12, theme().alpha(theme().textMuted, 0.7), devicePixelRatioF(), 1.9));
    chevron_->setFixedSize(16, 16);
    chevron_->setAlignment(Qt::AlignCenter);
    headLayout->addWidget(chevron_, 0, Qt::AlignVCenter);
    layout->addWidget(head_);

    body_ = new QWidget(this);
    auto *bodyLayout = new QVBoxLayout(body_);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);
    for (const WorkRowFinal &row : rows) {
      bodyLayout->addWidget(row.reasoning
                                ? static_cast<QWidget *>(new ReasoningBlockFinal(row.text, body_))
                                : static_cast<QWidget *>(new ToolCardFinal(row.tool, body_)));
    }
    body_->setVisible(open_);
    layout->addWidget(body_);
  }

protected:
  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
    if (label_ && label_->width() > 0) {
      label_->setText(QFontMetrics(label_->font()).elidedText(labelFull_, Qt::ElideRight, label_->width()));
    }
  }

  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (watched == label_ && event->type() == QEvent::Resize && label_->width() > 0) {
      label_->setText(QFontMetrics(label_->font()).elidedText(labelFull_, Qt::ElideRight, label_->width()));
    }
    if (watched == head_ && event->type() == QEvent::MouseButtonPress) {
      holdScrollAnchor(this);
      open_ = !open_;
      body_->setVisible(open_);
      chevron_->setPixmap(iconPixmap(open_ ? QStringLiteral("chevron-down") : QStringLiteral("chevron-right"),
                                     12, theme().alpha(theme().textMuted, 0.7), devicePixelRatioF(), 1.9));
      updateGeometry();
      return true;
    }
    return QWidget::eventFilter(watched, event);
  }

private:
  QWidget *head_ = nullptr;
  QWidget *body_ = nullptr;
  QLabel *label_ = nullptr;
  QLabel *chevron_ = nullptr;
  QString labelFull_;
  bool open_ = false;
};

class RetryNoteFinal : public QWidget {
public:
  RetryNoteFinal(int attempt, const QString &message, qint64 delayMs, QWidget *parent = nullptr)
      : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(9);
    layout->addWidget(new IconChip(QStringLiteral("circle-alert"), ChipTone::Warning, 24, this),
                      0, Qt::AlignTop);
    const QString delay = delayMs > 0
        ? (delayMs >= 1000 ? QStringLiteral(" (%1s)").arg(delayMs / 1000.0, 0, 'f', 1)
                           : QStringLiteral(" (%1ms)").arg(delayMs))
        : QString();
    const QString text = QStringLiteral("Retrying (attempt %1)%2%3")
                             .arg(attempt)
                             .arg(delay)
                             .arg(message.isEmpty() ? QString() : QStringLiteral(": ") + message);
    auto *label = makeTextLabel(text, 13, theme().textPrimary, this, QFont::Medium);
    label->setWordWrap(true);
    layout->addWidget(label, 1);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.alpha(t.warning, 0.40), 1));
    painter.setBrush(t.alpha(t.warning, 0.10));
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
  }
};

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
    painter.setPen(QPen(t.alpha(t.danger, 0.40), 1));
    painter.setBrush(t.alpha(t.danger, 0.10));
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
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
    painter.setPen(QPen(underMouse() ? t.border : t.borderTertiary, 1));
    painter.setBrush(underMouse() ? t.bgHover : (t.dark ? t.alpha(t.fillSecondary, 0.55) : t.alpha(t.bgMuted, 0.85)));
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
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
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 55));
    painter.drawRoundedRect(QRectF(3, 5, width() - 6, height() - 8), 12, 12);
    painter.setPen(QPen(t.border, 1));
    painter.setBrush(t.bgElevated);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -6.5), 12, 12);
  }
};

// thread.js renderUsagePill popover: "Turn usage" detail rows.
void showUsagePopover(QWidget *anchor, const QJsonObject &usage, const QJsonObject &timing)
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
  x = qBound(available.left(), x, available.right() - pop->width());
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
    painter.setPen(QPen(t.border, 1));
    painter.setBrush(t.bgContainer);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
    if (expanded_) {
      painter.setPen(QPen(t.borderTertiary, 1));
      painter.drawLine(QPointF(1, 42), QPointF(width() - 1, 42));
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
      const QFontMetrics fm(uiFont(11.5, QFont::Medium));
      setFixedWidth(fm.horizontalAdvance(label_) + 34);
    }

  protected:
    void paintEvent(QPaintEvent *) override
    {
      QPainter painter(this);
      painter.setRenderHint(QPainter::Antialiasing, true);
      const Theme &t = theme();
      const bool hot = underMouse() || isDown();
      if (ghost_) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(hot ? t.bgHover : Qt::transparent);
      } else {
        painter.setPen(QPen(hot ? t.borderStrong : t.borderSecondary, 1));
        painter.setBrush(hot ? t.bgMuted : t.bgElevated);
      }
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
      const QColor fg = hot ? t.textPrimary : (ghost_ ? t.textTertiary : t.textSecondary);
      paintIcon(painter, icon_, QRectF(8, (height() - 13) / 2.0, 13, 13), fg, 1.5);
      painter.setFont(uiFont(11.5, QFont::Medium));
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
      // conversation surface, not a plain grey box.
      painter.setPen(QPen(t.alpha(t.primary, 0.28), 1));
      painter.setBrush(t.alpha(t.primary, 0.12));
      painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 18, 18);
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
    label_->setFont(uiFont(10.5));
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
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgHover);
        painter.drawRoundedRect(rect(), 6, 6);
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

    worked_ = new WorkedLine(this);
    blocksHost_ = new QWidget(this);
    blocksLayout_ = new QVBoxLayout(blocksHost_);
    blocksLayout_->setContentsMargins(0, 0, 0, 0);
    blocksLayout_->setSpacing(10);
    blocksLayout_->addStretch(1);
    footer_ = new MessageFooter(this);
    layout->addWidget(worked_);
    layout->addWidget(blocksHost_);
    layout->addWidget(footer_);
    footer_->onCopy = [this] { if (onCopy) onCopy(content_); };
    footer_->onRetry = [this] { if (onRetry) onRetry(); };

    thinking_ = new ThinkingPanel(this);
    thinking_->onOpenSubagent = [this](const QString &childId) {
      if (onOpenSubagent) onOpenSubagent(childId);
    };
    thinking_->hide();
    body_ = new MarkdownView(this);
    body_->hide();

    renderTimer_ = new QTimer(this);
    renderTimer_->setSingleShot(true);
    renderTimer_->setInterval(50);
    connect(renderTimer_, &QTimer::timeout, this, [this] { refreshSteps(); });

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

  void setMessage(const Message &message)
  {
    message_ = message;
    content_ = message.content;
    parts_ = message.parts;
    tools_ = message.toolCalls;
    running_ = false;

    clearBlocks();
    qint64 worked = qint64(message.extra.value(QStringLiteral("timing")).toObject()
                               .value(QStringLiteral("durationMs")).toDouble());
    if (worked <= 0) worked = qint64(message.extra.value(QStringLiteral("workedMs")).toDouble());
    worked_->setElapsed(worked);

    const QVector<MsgBlock> blocks = messageBlocksOf(message);
    const bool timing = qEnvironmentVariableIsSet("LAZYCODER_DEBUG_TIMING");
    QElapsedTimer blockTimer;
    qint64 msTools = 0, msText = 0, msOther = 0;
    for (int bi = 0; bi < blocks.size();) {
      if (timing) blockTimer.restart();
      const MsgBlock &block = blocks[bi];
      QWidget *node = nullptr;
      if (block.type == QStringLiteral("reasoning") || block.type == QStringLiteral("tools")) {
        // T3 finished timeline: consecutive reasoning/tool entries with no
        // assistant text between them form one work run. A run of one
        // entry is a plain row; longer runs fold behind the summary
        // toggle (WorkGroupFinal).
        QVector<WorkRowFinal> run;
        while (bi < blocks.size()
               && (blocks[bi].type == QStringLiteral("reasoning") || blocks[bi].type == QStringLiteral("tools"))) {
          if (blocks[bi].type == QStringLiteral("reasoning")) {
            run.append({true, blocks[bi].text, ToolCall()});
          } else {
            for (const ToolCall &tool : blocks[bi].tools) run.append({false, {}, tool});
          }
          ++bi;
        }
        node = run.size() == 1
            ? (run.first().reasoning
                   ? static_cast<QWidget *>(new ReasoningBlockFinal(run.first().text, blocksHost_))
                   : static_cast<QWidget *>(new ToolCardFinal(run.first().tool, blocksHost_)))
            : static_cast<QWidget *>(new WorkGroupFinal(run, blocksHost_));
      } else if (block.type == QStringLiteral("text")) {
        auto *view = new MarkdownView(blocksHost_);
        view->setMarkdown(block.text);
        node = view;
        ++bi;
      } else if (block.type == QStringLiteral("retry")) {
        node = new RetryNoteFinal(block.attempt, block.message, block.delayMs, blocksHost_);
        ++bi;
      } else {
        ++bi;
      }
      if (node) blocksLayout_->insertWidget(blocksLayout_->count() - 1, node);
      if (timing) {
        if (block.type == QStringLiteral("text"))
          msText += blockTimer.elapsed();
        else if (block.type == QStringLiteral("tools") || block.type == QStringLiteral("reasoning"))
          msTools += blockTimer.elapsed();
        else
          msOther += blockTimer.elapsed();
      }
    }
    if (timing)
      qWarning() << "setMessage blocks=" << blocks.size() << "toolsRuns=" << msTools
                 << "ms text=" << msText << "ms other=" << msOther << "ms";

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
      connect(pill, &QAbstractButton::clicked, this, [pill, usage, timing] {
        showUsagePopover(pill, usage, timing);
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
    worked_->hide();
    content_ = live.content;
    message_.content = live.content;
    parts_ = live.parts;
    tools_ = live.toolCalls;
    startedAt_ = live.startedAt > 0 ? live.startedAt : nowMs();
    running_ = true;
    blocksLayout_->insertWidget(blocksLayout_->count() - 1, thinking_);
    blocksLayout_->insertWidget(blocksLayout_->count() - 1, body_);
    thinking_->setRunning(true);
    refreshSteps();
    applyTrailing();
    footer_->setActions(false, false);
  }

  void begin()
  {
    clearBlocks();
    worked_->hide();
    startedAt_ = nowMs();
    running_ = true;
    content_.clear();
    parts_ = QJsonArray();
    tools_.clear();
    bodyText_.clear();
    blocksLayout_->insertWidget(blocksLayout_->count() - 1, thinking_);
    blocksLayout_->insertWidget(blocksLayout_->count() - 1, body_);
    thinking_->setRunning(true);
    thinking_->setVisible(true); // live header (orb + elapsed) from turn start
    if (uiAnimationsEnabled()) fadeIn(thinking_, 260);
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
    partsBuffer_.append(parts_, QStringLiteral("reasoning"), delta);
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
    for (ToolCall &tool : tools_) {
      if (tool.id == call.id) { tool = call; break; }
    }
    thinking_->updateTool(call);
    refreshSteps();
  }

  void retryStatus(int attempt, const QString &messageText, qint64 delayMs)
  {
    partsBuffer_.flush(parts_);
    appendMessageRetryPart(parts_, attempt, messageText, delayMs);
    refreshSteps();
  }

  void finish()
  {
    running_ = false;
    if (renderTimer_->isActive()) renderTimer_->stop();
    refreshSteps(); // flushes coalesced reasoning/text deltas (incl. applyTrailing)
    body_->finalizeStreaming(); // exact full render after incremental streaming
    thinking_->setRunning(false);
    worked_->setElapsed(nowMs() - startedAt_);
    footer_->setTimestamp(nowMs());
    footer_->setActions(!content_.isEmpty(), true);
    // A round that produced nothing visible (e.g. marker-only goal reply)
    // must not leave a bare "Worked for Ns" stub behind.
    if (content_.trimmed().isEmpty() && tools_.isEmpty()) hide();
  }

  void fail(const QString &error)
  {
    running_ = false;
    if (renderTimer_->isActive()) renderTimer_->stop();
    refreshSteps();
    body_->finalizeStreaming();
    thinking_->setRunning(false);
    footer_->setError(error.isEmpty() ? QStringLiteral("Stopped") : error);
    footer_->setActions(!content_.isEmpty(), true);
  }

protected:
  void enterEvent(QEnterEvent *) override { footer_->setHovered(true); }
  void leaveEvent(QEvent *) override { footer_->setHovered(false); }

private:
  void clearBlocks()
  {
    if (thinking_) thinking_->hide();
    if (body_) body_->hide();
    while (blocksLayout_->count() > 1) {
      QLayoutItem *item = blocksLayout_->takeAt(0);
      if (QWidget *widget = item->widget()) {
        if (widget != thinking_ && widget != body_) widget->deleteLater();
        else widget->hide();
      }
      delete item;
    }
  }

  void refreshSteps()
  {
    partsBuffer_.flush(parts_);
    QHash<QString, ToolCall> toolsById;
    for (const ToolCall &tool : tools_) toolsById.insert(tool.id, tool);
    const QVector<MsgStep> steps = thinkingStepsOf(parseMsgParts(parts_), toolsById);
    thinking_->setSteps(toThinkingParts(steps), tools_);
    thinking_->setVisible(running_ || !steps.isEmpty());
    // Text that stopped being trailing becomes a note step; the body only
    // ever shows the current trailing text.
    applyTrailing();
  }

  void applyTrailing()
  {
    const QString trailing = trailingTextOf(parseMsgParts(parts_));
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

  WorkedLine *worked_ = nullptr;
  QWidget *blocksHost_ = nullptr;
  QVBoxLayout *blocksLayout_ = nullptr;
  ThinkingPanel *thinking_ = nullptr;
  MarkdownView *body_ = nullptr;
  MessageFooter *footer_ = nullptr;
  QTimer *renderTimer_ = nullptr;
  Message message_;
  QString content_;
  QString bodyText_;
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

ThreadView::ThreadView(QWidget *parent) : QWidget(parent)
{
  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  scroll_ = new ScrollArea(this);
  scroll_->setBackgroundRole(false);
  content_ = new QWidget;
  layout_ = new QVBoxLayout(content_);
  layout_->setContentsMargins(26, 22, 26, 32);
  layout_->setSpacing(24);
  layout_->addStretch(1);
  scroll_->setWidget(content_);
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
  subtitle->setFont(uiFont(11.5));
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
}

bool ThreadView::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == content_ && event->type() == QEvent::LayoutRequest && !layoutSyncPending_) {
    layoutSyncPending_ = true;
    QTimer::singleShot(0, this, [this] {
      layoutSyncPending_ = false;
      if (!scroll_ || !content_) return;
      if (layout_) layout_->activate();
      // Child rows can change height without the scroll area noticing (a
      // wrapped note shrinking after its first layout, or a work group
      // expanding). Re-run QScrollArea's heightForWidth pass so the content
      // keeps its true height and no blank gap appears at the bottom.
      scroll_->setWidgetResizable(true);
    });
  }
  return QWidget::eventFilter(watched, event);
}

void ThreadView::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  updateContentWidth();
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

void ThreadView::clearMessages()
{
  live_.clear();
  while (layout_->count() > 2) { // keep the empty widget and the stretch
    QLayoutItem *item = layout_->takeAt(1);
    if (QWidget *widget = item->widget()) widget->deleteLater();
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
    auto *card = new CompactionCard(message, content_);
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
  layout->setContentsMargins(0, 0, 0, 0);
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
  mix(quint64(session.updatedAt));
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
  const QString signature = session.id + QLatin1Char('|') + QString::number(h, 16);
  if (signature == lastSessionSignature_) return;
  lastSessionSignature_ = signature;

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
    view->setStreaming(*live);
    layout_->insertWidget(layout_->count() - 1, view);
    live_.insert(live->requestId, view);
  }
  layout_->setEnabled(true);
  content_->setUpdatesEnabled(true);
  scrollToBottom();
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

void ThreadView::retryStatus(const QString &requestId, int attempt, const QString &message, qint64 delayMs)
{
  if (auto *view = liveMessage(requestId)) view->retryStatus(attempt, message, delayMs);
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
  QTimer::singleShot(0, this, [this] {
    scroll_->verticalScrollBar()->setValue(scroll_->verticalScrollBar()->maximum());
  });
}

void ThreadView::holdScrollPosition()
{
  stickToBottom_ = false;
}

} // namespace lazycoder


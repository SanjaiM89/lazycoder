#include "ui/reviewpanel.h"

#include "core/diff.h"
#include "core/theme.h"
#include "ui/glass_surfaces.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include "ui/glass_prompts.h"
#include "ui/glasscontextmenu.h"

#include <QApplication>
#include <QClipboard>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHash>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QTextDocument>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace lazycoder {

namespace {

struct FileBadge {
  QString label;
  QColor color;
};

QString glassInk(int alpha)
{
  return QStringLiteral("rgba(255,255,255,%1)").arg(alpha);
}

QString glassAccentCss(int alpha)
{
  const QColor a = backdrop::accent();
  return QStringLiteral("rgba(%1,%2,%3,%4)").arg(a.red()).arg(a.green()).arg(a.blue()).arg(alpha);
}

FileBadge badgeForPath(const QString &path, const Theme &t)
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

// Compute common prefix/suffix range for word-level intra-line diff highlight.
QPair<int, int> diffSpan(const QString &a, const QString &b)
{
  int prefix = 0;
  const int minLen = qMin(a.size(), b.size());
  while (prefix < minLen && a.at(prefix) == b.at(prefix)) ++prefix;
  int suffix = 0;
  while (suffix < minLen - prefix && a.at(a.size() - 1 - suffix) == b.at(b.size() - 1 - suffix))
    ++suffix;
  return {prefix, a.size() - suffix};
}

// Minimal syntax tint for diff lines rendered directly with QPainter.
struct CodeSpan {
  int start = 0;
  int len = 0;
  QColor color;
};

QVector<CodeSpan> tintLine(const QString &text, const Theme &t)
{
  QVector<CodeSpan> spans;
  static const QRegularExpression commentRx(QStringLiteral("(//.*$|#(?![a-zA-Z0-9_]+\\s).*$)"));
  static const QRegularExpression stringRx(QStringLiteral("\"([^\"\\\\]|\\\\.)*\"|'([^'\\\\]|\\\\.)*'"));
  static const QRegularExpression keywordRx(
      QStringLiteral("\\b(const|let|var|auto|if|else|for|while|return|void|bool|int|qint64|double|float|"
                     "class|struct|enum|public|private|protected|namespace|using|static|inline|virtual|"
                     "override|explicit|true|false|nullptr|function|async|await|import|export|from|def|"
                     "fn|pub|impl|match|mut|switch|case|break|continue|new|delete|this|try|catch|throw)\\b"));
  static const QRegularExpression numberRx(QStringLiteral("\\b\\d+(\\.\\d+)?\\b"));
  static const QRegularExpression callRx(QStringLiteral("\\b([a-zA-Z_][a-zA-Z0-9_]*)\\s*(?=\\()"));

  const QColor kwColor = t.dark ? QColor(QStringLiteral("#cf828b")) : QColor(QStringLiteral("#a8525c"));
  const QColor strColor = t.dark ? QColor(QStringLiteral("#a4bc7d")) : QColor(QStringLiteral("#4b6f47"));
  const QColor numColor = t.dark ? QColor(QStringLiteral("#d4b880")) : QColor(QStringLiteral("#9a773c"));
  const QColor fnColor = t.dark ? QColor(QStringLiteral("#8eb8ab")) : QColor(QStringLiteral("#3f756d"));
  const QColor comColor = t.dark ? QColor(QStringLiteral("#697372")) : QColor(QStringLiteral("#8b938c"));

  // Check if entire tail is a comment first.
  const QString trimmed = text.trimmed();
  if (trimmed.startsWith(QStringLiteral("//")) || (trimmed.startsWith(QLatin1Char('#')) && !trimmed.startsWith(QStringLiteral("#include")))) {
    spans.append({0, int(text.size()), comColor});
    return spans;
  }

  auto addMatches = [&](const QRegularExpression &rx, const QColor &col) {
    auto it = rx.globalMatch(text);
    while (it.hasNext()) {
      const auto m = it.next();
      spans.append({int(m.capturedStart(0)), int(m.capturedLength(0)), col});
    }
  };
  addMatches(callRx, fnColor);
  addMatches(numberRx, numColor);
  addMatches(keywordRx, kwColor);
  addMatches(stringRx, strColor);
  const auto cm = commentRx.match(text);
  if (cm.hasMatch() && !trimmed.startsWith(QStringLiteral("#include"))) {
    spans.append({int(cm.capturedStart(0)), int(cm.capturedLength(0)), comColor});
  }
  return spans;
}

void drawTintedText(QPainter &painter, const QRectF &rect, const QString &text,
                    const QFont &font, const QColor &baseColor,
                    int hlStart, int hlEnd, const QColor &hlBg,
                    int searchStart, int searchLen, const QColor &searchBg,
                    const Theme &t)
{
  painter.setFont(font);
  const QFontMetricsF fm(font);
  const qreal baseY = rect.top() + (rect.height() + fm.ascent() - fm.descent()) / 2.0;
  const qreal x0 = rect.left();

  // Intra-line word-diff highlight behind changed substring.
  if (hlEnd > hlStart && hlStart >= 0 && hlEnd <= text.size()) {
    const qreal sx = x0 + fm.horizontalAdvance(text.left(hlStart));
    const qreal sw = qMax(4.0, fm.horizontalAdvance(text.mid(hlStart, hlEnd - hlStart)));
    painter.fillRect(QRectF(sx, rect.top() + 1.0, sw, rect.height() - 2.0), hlBg);
  }
  // Active search match highlight.
  if (searchLen > 0 && searchStart >= 0 && searchStart + searchLen <= text.size()) {
    const qreal sx = x0 + fm.horizontalAdvance(text.left(searchStart));
    const qreal sw = fm.horizontalAdvance(text.mid(searchStart, searchLen));
    painter.fillRect(QRectF(sx, rect.top() + 1.0, sw, rect.height() - 2.0), searchBg);
  }

  // Paint character color map from syntax spans.
  QVector<QColor> colors(text.size(), baseColor);
  const QVector<CodeSpan> spans = tintLine(text, t);
  for (const CodeSpan &s : spans) {
    const int end = qMin(int(text.size()), s.start + s.len);
    for (int i = qMax(0, s.start); i < end; ++i) colors[i] = s.color;
  }

  qreal x = x0;
  int i = 0;
  while (i < text.size()) {
    const QColor c = colors[i];
    int j = i + 1;
    while (j < text.size() && colors[j] == c) ++j;
    const QString run = text.mid(i, j - i);
    painter.setPen(c);
    painter.drawText(QPointF(x, baseY), run);
    x += fm.horizontalAdvance(run);
    i = j;
  }
}

QString runGit(const QString &cwd, const QStringList &args, int *exitCode = nullptr)
{
  QProcess proc;
  proc.setWorkingDirectory(cwd);
  proc.start(QStringLiteral("git"), args);
  proc.waitForFinished(15000);
  if (exitCode) *exitCode = proc.exitCode();
  const QString out = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
  const QString err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
  return proc.exitCode() == 0 ? out : (err.isEmpty() ? out : err);
}

// Inline rounded comment box ("Leave a comment" -> Cancel / Add Comment).
class CommentEditorBox : public QWidget {
public:
  explicit CommentEditorBox(int lineNo, QWidget *parent = nullptr) : QWidget(parent)
  {
    repaintOnThemeChange(this);
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(14, 10, 14, 10);
    root->setSpacing(8);

    edit_ = new QPlainTextEdit(this);
    edit_->setPlaceholderText(QStringLiteral("Leave a comment on line %1…").arg(lineNo));
    edit_->setFixedHeight(58);
    edit_->setFont(uiFont(12));
    edit_->setFrameShape(QFrame::NoFrame);
    const Theme &t = theme();
    edit_->setStyleSheet(QStringLiteral("background: transparent; color: %1; border: none;")
                             .arg(backdrop::active() ? glassInk(235) : t.textPrimary.name()));
    root->addWidget(edit_);

    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(0, 0, 0, 0);
    bar->setSpacing(8);

    auto *cancel = new QPushButton(QStringLiteral("Cancel"), this);
    cancel->setFlat(true);
    cancel->setCursor(Qt::PointingHandCursor);
    cancel->setFont(uiFont(12, QFont::Medium));
    const QString cancelHover = backdrop::active() ? glassInk(12) : t.bgHover.name(QColor::HexArgb);
    cancel->setStyleSheet(QStringLiteral("QPushButton { color: %1; border: none; padding: 4px 10px; border-radius: 6px; }"
                                         "QPushButton:hover { background: %2; color: %3; }")
                              .arg(backdrop::active() ? glassInk(166) : t.textSecondary.name(),
                                   cancelHover,
                                   backdrop::active() ? glassInk(235) : t.textPrimary.name()));
    connect(cancel, &QPushButton::clicked, this, [this] { if (onCancel) onCancel(); });
    bar->addWidget(cancel);
    bar->addStretch(1);

    auto *submit = new QPushButton(QStringLiteral("Add Comment"), this);
    submit->setCursor(Qt::PointingHandCursor);
    submit->setFont(uiFont(12, QFont::DemiBold));
    submit->setFixedHeight(28);
    const QColor submitBg = backdrop::active() ? backdrop::accent() : t.info;
    const QColor submitHover = backdrop::active() ? backdrop::accent().lighter(115) : t.primaryHover;
    submit->setStyleSheet(
        QStringLiteral("QPushButton { background: %1; color: %2; border: none; padding: 0 14px; border-radius: 7px; }"
                       "QPushButton:hover { background: %3; }")
            .arg(submitBg.name(), t.primaryFg.name(), submitHover.name()));
    connect(submit, &QPushButton::clicked, this, [this] {
      const QString txt = edit_->toPlainText().trimmed();
      if (!txt.isEmpty() && onSubmit) onSubmit(txt);
    });
    bar->addWidget(submit);
    root->addLayout(bar);
  }

  void focusEditor() { edit_->setFocus(); }

  std::function<void()> onCancel;
  std::function<void(const QString &)> onSubmit;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(8.5, 4.5, -8.5, -4.5);
    if (!backdrop::surface(this, p, bounds, 10, backdrop::Level::Card)) {
      p.setPen(QPen(t.borderStrong, 1));
      p.setBrush(t.bgElevated);
      p.drawRoundedRect(bounds, 10, 10);
    }
  }

private:
  QPlainTextEdit *edit_ = nullptr;
};

// Saved comment pill displayed inline under a commented diff line.
class SavedCommentCard : public QWidget {
public:
  explicit SavedCommentCard(const ReviewComment &comment, QWidget *parent = nullptr) : QWidget(parent)
  {
    repaintOnThemeChange(this);
    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(18, 8, 14, 8);
    root->setSpacing(8);

    const Theme &t = theme();
    auto *lineTag = new QLabel(QStringLiteral("L%1").arg(comment.lineNo), this);
    lineTag->setFont(codeFont(10));
    lineTag->setStyleSheet(QStringLiteral("background: %1; color: %2; border-radius: 4px; padding: 1px 6px;")
                               .arg(backdrop::active() ? glassInk(26) : t.bgMuted.name(),
                                    t.accent.name()));
    root->addWidget(lineTag, 0, Qt::AlignTop);

    auto *body = new QLabel(comment.text, this);
    body->setWordWrap(true);
    body->setFont(uiFont(12));
    QPalette bp;
    bp.setColor(QPalette::WindowText, t.textPrimary);
    body->setPalette(bp);
    root->addWidget(body, 1);

    auto *sendBtn = new QPushButton(QStringLiteral("Ask agent"), this);
    sendBtn->setCursor(Qt::PointingHandCursor);
    sendBtn->setFont(uiFont(11, QFont::Medium));
    sendBtn->setFixedHeight(24);
    const bool glassCard = backdrop::active();
    sendBtn->setStyleSheet(
        glassCard
            ? QStringLiteral("QPushButton { background: %1; color: %2; border: none; border-radius: 5px; padding: 0 8px; }"
                             "QPushButton:hover { background: %3; }")
                  .arg(glassInk(14), glassInk(235), glassInk(22))
            : QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid %3; border-radius: 5px; padding: 0 8px; }"
                             "QPushButton:hover { background: %4; }")
                  .arg(t.bgContainer.name(), t.textPrimary.name(),
                       t.borderSecondary.name(), t.bgMuted.name()));
    connect(sendBtn, &QPushButton::clicked, this, [this] { if (onSend) onSend(); });
    root->addWidget(sendBtn, 0, Qt::AlignTop);

    auto *delBtn = new IconButton(QStringLiteral("trash"), 12, this);
    delBtn->setFixedSize(24, 24);
    delBtn->setRadius(5);
    delBtn->setToolTip(QStringLiteral("Delete comment"));
    connect(delBtn, &QAbstractButton::clicked, this, [this] { if (onDelete) onDelete(); });
    root->addWidget(delBtn, 0, Qt::AlignTop);
  }

  std::function<void()> onSend;
  std::function<void()> onDelete;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(8.5, 2.5, -8.5, -2.5);
    if (!backdrop::surface(this, p, bounds, 8, backdrop::Level::Card)) {
      p.setPen(QPen(t.alpha(t.accent, 0.55), 1));
      p.setBrush(t.alpha(t.accent, 0.08));
      p.drawRoundedRect(bounds, 8, 8);
    }
  }
};

// Expandable gap separator between diff hunks: "+N more lines" + "+10" top / "+10" bottom.
class HunkGapRow : public QWidget {
public:
  HunkGapRow(int hiddenCount, QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(32);
    repaintOnThemeChange(this);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 12, 0);
    layout->setSpacing(6);
    layout->addStretch(1);

    const Theme &t = theme();
    const bool glassPill = backdrop::active();
    const QString pillCss = glassPill
        ? QStringLiteral(
              "QPushButton { background: %1; color: %2; border: none; border-radius: 5px; padding: 1px 10px; }"
              "QPushButton:hover { background: %3; color: %4; }")
              .arg(glassInk(14), glassInk(166), glassInk(22), glassInk(235))
        : QStringLiteral(
              "QPushButton { background: %1; color: %2; border: 1px solid %3; border-radius: 5px; padding: 1px 10px; }"
              "QPushButton:hover { background: %4; color: %5; border-color: %6; }")
              .arg(t.bgElevated.name(), t.textSecondary.name(),
                   t.borderSecondary.name(), t.bgMuted.name(), t.textPrimary.name(),
                   t.borderStrong.name());

    auto *allBtn = new QPushButton(
        QStringLiteral("+%1 more line%2").arg(hiddenCount).arg(hiddenCount == 1 ? QString() : QStringLiteral("s")),
        this);
    allBtn->setCursor(Qt::PointingHandCursor);
    allBtn->setFont(uiFont(11, QFont::Medium));
    allBtn->setFixedHeight(24);
    allBtn->setStyleSheet(pillCss);
    connect(allBtn, &QPushButton::clicked, this, [this] { if (onExpandAll) onExpandAll(); });
    layout->addWidget(allBtn);

    if (hiddenCount > 10) {
      auto *topTen = new QPushButton(QStringLiteral("↑ +10"), this);
      topTen->setCursor(Qt::PointingHandCursor);
      topTen->setFont(uiFont(10));
      topTen->setFixedHeight(24);
      topTen->setToolTip(QStringLiteral("Show 10 more lines above"));
      topTen->setStyleSheet(pillCss);
      connect(topTen, &QPushButton::clicked, this, [this] { if (onExpandTop) onExpandTop(10); });
      layout->addWidget(topTen);

      auto *botTen = new QPushButton(QStringLiteral("↓ +10"), this);
      botTen->setCursor(Qt::PointingHandCursor);
      botTen->setFont(uiFont(10));
      botTen->setFixedHeight(24);
      botTen->setToolTip(QStringLiteral("Show 10 more lines below"));
      botTen->setStyleSheet(pillCss);
      connect(botTen, &QPushButton::clicked, this, [this] { if (onExpandBottom) onExpandBottom(10); });
      layout->addWidget(botTen);
    }

    layout->addStretch(1);
  }

  std::function<void()> onExpandAll;
  std::function<void(int)> onExpandTop;
  std::function<void(int)> onExpandBottom;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    const Theme &t = theme();
    if (!backdrop::active()) {
      p.fillRect(rect(), t.dark ? t.bgContainer : t.bgSubtle);
      p.setPen(QPen(t.borderTertiary, 1));
      p.drawLine(0, 0, width(), 0);
      p.drawLine(0, height() - 1, width(), height() - 1);
    }
  }
};

// One rendered diff line (unified mode) with syntax tint, intra-line highlight,
// hover "+" comment trigger, and click-to-comment support.
class DiffCodeLine : public QWidget {
public:
  struct Info {
    int lineNo = 0; // display line number (new for +/context, old for -)
    QChar type = QLatin1Char(' '); // ' ', '+', '-'
    QString text;
    int hlStart = -1;
    int hlEnd = -1;
    int searchStart = -1;
    int searchLen = 0;
    bool isActiveMatch = false;
  };

  explicit DiffCodeLine(const Info &info, QWidget *parent = nullptr) : QWidget(parent), info_(info)
  {
    setObjectName(QStringLiteral("reviewDiffLine"));
    setProperty("reviewDiffLine", true);
    setProperty("reviewLineText", info.text);
    setFixedHeight(21);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
  }

  void setSearchMatch(int start, int len, bool active)
  {
    if (info_.searchStart == start && info_.searchLen == len && info_.isActiveMatch == active) return;
    info_.searchStart = start;
    info_.searchLen = len;
    info_.isActiveMatch = active;
    update();
  }

  const Info &info() const { return info_; }
  std::function<void()> onCommentRequested;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    const Theme &t = theme();
    const bool add = info_.type == QLatin1Char('+');
    const bool del = info_.type == QLatin1Char('-');

    QColor bg = (backdrop::active() && !add && !del) ? QColor(Qt::transparent) : t.bgBase;
    QColor numColor = t.textMuted;
    QColor hlBg = Qt::transparent;
    if (add) {
      bg = t.dark ? QColor(36, 72, 46, 130) : t.alpha(t.success, 0.14);
      hlBg = t.dark ? QColor(78, 152, 92, 145) : t.alpha(t.success, 0.30);
      numColor = t.success;
    } else if (del) {
      bg = t.dark ? QColor(86, 36, 44, 135) : t.alpha(t.danger, 0.14);
      hlBg = t.dark ? QColor(168, 62, 74, 155) : t.alpha(t.danger, 0.30);
      numColor = t.danger;
    }
    p.fillRect(rect(), bg);
    if (underMouse()) p.fillRect(rect(), t.alpha(t.textPrimary, 0.04));

    // Line number gutter
    const QFont numFont = codeFont(10.5);
    p.setFont(numFont);
    p.setPen(numColor);
    const QString numStr = info_.lineNo > 0 ? QString::number(info_.lineNo) : QString();
    p.drawText(QRectF(4, 0, 38, height()), Qt::AlignRight | Qt::AlignVCenter, numStr);

    // Subtle "+" comment affordance on hover
    if (underMouse()) {
      p.setPen(Qt::NoPen);
      p.setBrush(t.info);
      p.drawRoundedRect(QRectF(46, 3, 15, 15), 4, 4);
      paintIcon(p, QStringLiteral("plus"), QRectF(49, 6, 9, 9), t.primaryFg, 1.8);
    }

    const QColor searchBg = info_.isActiveMatch ? t.alpha(t.warning, 0.55) : t.alpha(t.warning, 0.25);
    drawTintedText(p, QRectF(66, 0, width() - 74, height()), info_.text, codeFont(11.5),
                   (add || del) ? t.textPrimary : t.textSecondary,
                   info_.hlStart, info_.hlEnd, hlBg,
                   info_.searchStart, info_.searchLen, searchBg, t);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && onCommentRequested) {
      onCommentRequested();
      event->accept();
      return;
    }
    QWidget::mousePressEvent(event);
  }

private:
  Info info_;
};

} // namespace

// ------------------------------------------------------------ FileSectionWidget
class ReviewPanel::FileSectionWidget : public QWidget {
public:
  FileSectionWidget(const Change &change, bool collapsed,
                    const QVector<ReviewComment> &comments, QWidget *parent = nullptr)
      : QWidget(parent), change_(change), collapsed_(collapsed), comments_(comments)
  {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // File header (language badge + basename + dir + +A -D + chevron)
    head_ = new QWidget(this);
    head_->setFixedHeight(34);
    head_->setCursor(Qt::PointingHandCursor);
    head_->setAttribute(Qt::WA_Hover);
    head_->setAutoFillBackground(!backdrop::active());
    auto *hl = new QHBoxLayout(head_);
    hl->setContentsMargins(12, 0, 12, 0);
    hl->setSpacing(8);

    const Theme &t = theme();
    const FileBadge badge = badgeForPath(change.path, t);
    if (!badge.label.isEmpty()) {
      auto *b = new QLabel(badge.label, head_);
      b->setFont(codeFont(10));
      b->setFixedWidth(24);
      b->setAlignment(Qt::AlignCenter);
      QPalette bp;
      bp.setColor(QPalette::WindowText, badge.color);
      b->setPalette(bp);
      hl->addWidget(b);
    } else {
      auto *ico = new QLabel(head_);
      ico->setFixedSize(20, 16);
      ico->setPixmap(iconPixmap(QStringLiteral("file"), 13, t.textTertiary, devicePixelRatioF()));
      hl->addWidget(ico);
    }

    const QFileInfo fi(change.path);
    const QString base = fi.fileName().isEmpty() ? change.path : fi.fileName();
    const QString dir = fi.path() == QStringLiteral(".") ? QString() : fi.path();
    auto *baseLabel = new QLabel(base, head_);
    baseLabel->setFont(uiFont(12, QFont::DemiBold));
    QPalette basePal;
    basePal.setColor(QPalette::WindowText, t.textPrimary);
    baseLabel->setPalette(basePal);
    hl->addWidget(baseLabel);

    if (!dir.isEmpty()) {
      auto *dirLabel = new QLabel(dir, head_);
      dirLabel->setFont(uiFont(11));
      QPalette dirPal;
      dirPal.setColor(QPalette::WindowText, t.textMuted);
      dirLabel->setPalette(dirPal);
      dirLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      dirLabel->setToolTip(change.path);
      hl->addWidget(dirLabel, 1);
    } else {
      hl->addStretch(1);
    }

    const bool hasStats = change.extra.contains(QStringLiteral("additions"))
        || change.extra.contains(QStringLiteral("deletions"));
    addLbl_ = new QLabel(hasStats ? QStringLiteral("+%1").arg(change.extra.value(QStringLiteral("additions")).toInt())
                                  : QStringLiteral("+…"), head_);
    addLbl_->setObjectName(QStringLiteral("reviewAddCount"));
    addLbl_->setFont(codeFont(10.5));
    QPalette ap;
    ap.setColor(QPalette::WindowText, t.success);
    addLbl_->setPalette(ap);
    hl->addWidget(addLbl_);

    delLbl_ = new QLabel(hasStats ? QStringLiteral("-%1").arg(change.extra.value(QStringLiteral("deletions")).toInt())
                                  : QStringLiteral("-…"), head_);
    delLbl_->setObjectName(QStringLiteral("reviewDelCount"));
    delLbl_->setFont(codeFont(10.5));
    QPalette dp;
    dp.setColor(QPalette::WindowText, t.danger);
    delLbl_->setPalette(dp);
    hl->addWidget(delLbl_);

    chevron_ = new QLabel(head_);
    chevron_->setFixedSize(14, 14);
    chevron_->setAlignment(Qt::AlignCenter);
    hl->addWidget(chevron_);

    head_->installEventFilter(this);
    root->addWidget(head_);

    bodyHost_ = new QWidget(this);
    bodyLayout_ = new QVBoxLayout(bodyHost_);
    bodyLayout_->setContentsMargins(0, 0, 0, 0);
    bodyLayout_->setSpacing(0);
    root->addWidget(bodyHost_);

    applyHeadTheme();
    bodyHost_->setVisible(!collapsed_);
    if (!hasStats) startStatsLoad();
    if (!collapsed_) startLoad();
  }

  const QString &path() const { return change_.path; }
  bool isCollapsed() const { return collapsed_; }

  void setCollapsed(bool collapsed)
  {
    if (collapsed_ == collapsed) return;
    collapsed_ = collapsed;
    bodyHost_->setVisible(!collapsed_);
    updateChevron();
    if (!collapsed_) {
      if (!diffReady_) startLoad();
      else if (commentsDirty_ || (lineWidgets_.isEmpty() && visibleCount_ > 0)) rebuildLines();
    }
    if (onToggleCollapsed) onToggleCollapsed(change_.path, collapsed_);
  }

  void setComments(const QVector<ReviewComment> &comments)
  {
    comments_ = comments;
    if (diffReady_ && !collapsed_) rebuildLines();
    else commentsDirty_ = true;
  }

  QVector<DiffCodeLine *> lineWidgets() const { return lineWidgets_; }

  bool diffReady() const { return diffReady_; }
  const DiffRows &diff() const { return diff_; }
  bool isRowVisible(int rowIndex) const
  {
    return rowIndex >= 0 && rowIndex < visible_.size() && visible_[rowIndex];
  }
  void ensureDiffLoaded()
  {
    if (!diffReady_ && !loading_) startLoad();
  }
  DiffCodeLine *lineForRow(int rowIndex) const { return rowWidgets_.value(rowIndex, nullptr); }

  void revealRow(int rowIndex)
  {
    if (!diffReady_ || rowIndex < 0 || rowIndex >= diff_.rows.size()) return;
    bool becameVisible = false;
    if (!visible_[rowIndex]) {
      visible_[rowIndex] = true;
      ++visibleCount_;
      becameVisible = true;
    }
    if (becameVisible || !rowWidgets_.contains(rowIndex)) {
      int ordinal = 0;
      for (int i = 0; i <= rowIndex; ++i)
        if (visible_[i]) ++ordinal;
      renderLimit_ = qMax(renderLimit_, qMin(visibleCount_ + 64, ordinal + 64));
      rebuildLines();
      if (!rowWidgets_.contains(rowIndex)) {
        renderLimit_ = visibleCount_ + 64;
        rebuildLines();
      }
    }
  }

  void setSearchHighlight(int rowIndex, int start, int len, bool active)
  {
    if (DiffCodeLine *lw = rowWidgets_.value(rowIndex, nullptr)) lw->setSearchMatch(start, len, active);
  }

  void clearSearchHighlights()
  {
    for (DiffCodeLine *lw : rowWidgets_) lw->setSearchMatch(-1, 0, false);
  }

  std::function<void(const QString &, bool)> onToggleCollapsed;
  std::function<void(const QString &, int, const QString &, const QString &)> onAddComment;
  std::function<void(const QString &)> onDeleteComment;
  std::function<void(const ReviewComment &)> onSendComment;
  std::function<void()> onDiffReady;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (watched == head_ && event->type() == QEvent::MouseButtonRelease) {
      auto *me = static_cast<QMouseEvent *>(event);
      if (me->button() == Qt::LeftButton) {
        setCollapsed(!collapsed_);
        return true;
      }
    }
    return QWidget::eventFilter(watched, event);
  }

private:
  static constexpr int kInitialRows = 120;
  static constexpr int kChunkRows = 120;

  void initVisibility()
  {
    constexpr int kCtx = 3;
    visible_.fill(false, diff_.rows.size());
    bool anyChange = false;
    for (int i = 0; i < diff_.rows.size(); ++i) {
      if (diff_.rows[i].type != QLatin1Char(' ')) {
        anyChange = true;
        const int lo = qMax(0, i - kCtx);
        const int hi = qMin(int(diff_.rows.size()) - 1, i + kCtx);
        for (int j = lo; j <= hi; ++j) visible_[j] = true;
      }
    }
    if (!anyChange) visible_.fill(true, diff_.rows.size());
    visibleCount_ = 0;
    for (bool v : visible_) if (v) ++visibleCount_;
  }

  void startStatsLoad()
  {
    auto *watcher = new QFutureWatcher<QPair<int, int>>(this);
    connect(watcher, &QFutureWatcher<QPair<int, int>>::finished, this, [this, watcher]() {
      const QPair<int, int> stats = watcher->result();
      watcher->deleteLater();
      if (diffReady_ || !addLbl_ || !delLbl_) return;
      addLbl_->setText(QStringLiteral("+%1").arg(stats.first));
      delLbl_->setText(QStringLiteral("-%1").arg(stats.second));
    });
    const QString before = change_.before;
    const QString after = change_.after;
    watcher->setFuture(QtConcurrent::run([before, after]() { return diffStats(before, after); }));
  }

  void startLoad()
  {
    if (diffReady_) {
      rebuildLines();
      return;
    }
    if (loading_) return;
    loading_ = true;
    if (!loadingRow_) {
      loadingRow_ = new QLabel(QStringLiteral("Loading diff…"), bodyHost_);
      loadingRow_->setObjectName(QStringLiteral("reviewLoadingRow"));
      loadingRow_->setFixedHeight(30);
      loadingRow_->setFont(uiFont(11));
      loadingRow_->setContentsMargins(12, 0, 0, 0);
      QPalette lp;
      lp.setColor(QPalette::WindowText, theme().textMuted);
      loadingRow_->setPalette(lp);
      bodyLayout_->addWidget(loadingRow_);
      loadingRow_->show();
    }
    auto *watcher = new QFutureWatcher<DiffRows>(this);
    connect(watcher, &QFutureWatcher<DiffRows>::finished, this, [this, watcher]() {
      const DiffRows result = watcher->result();
      watcher->deleteLater();
      loading_ = false;
      diff_ = result;
      diffReady_ = true;
      initVisibility();
      if (addLbl_) addLbl_->setText(QStringLiteral("+%1").arg(diff_.additions));
      if (delLbl_) delLbl_->setText(QStringLiteral("-%1").arg(diff_.deletions));
      if (loadingRow_) {
        bodyLayout_->removeWidget(loadingRow_);
        loadingRow_->deleteLater();
        loadingRow_ = nullptr;
      }
      renderLimit_ = kInitialRows;
      if (!collapsed_) rebuildLines();
      if (onDiffReady) onDiffReady();
    });
    const QString before = change_.before;
    const QString after = change_.after;
    watcher->setFuture(QtConcurrent::run([before, after]() { return computeDiffRows(before, after); }));
  }

  void applyHeadTheme()
  {
    const Theme &t = theme();
    head_->setAutoFillBackground(!backdrop::active());
    QPalette hp = head_->palette();
    const QColor headBg = backdrop::active() ? QColor(Qt::transparent) : t.bgSubtle;
    hp.setColor(QPalette::Window, headBg);
    hp.setColor(QPalette::Base, headBg);
    head_->setPalette(hp);
    head_->setStyleSheet(backdrop::active()
                             ? QString()
                             : QStringLiteral("border-top: 1px solid %1; border-bottom: 1px solid %1;")
                                   .arg(t.borderTertiary.name()));
    updateChevron();
  }

  void updateChevron()
  {
    chevron_->setPixmap(iconPixmap(
        collapsed_ ? QStringLiteral("chevron-right") : QStringLiteral("chevron-down"),
        12, theme().textTertiary, devicePixelRatioF()));
  }

  void rebuildLines()
  {
    commentsDirty_ = false;
    lineWidgets_.clear();
    rowWidgets_.clear();
    while (bodyLayout_->count() > 0) {
      QLayoutItem *item = bodyLayout_->takeAt(0);
      if (QWidget *w = item->widget()) {
        w->hide();
        w->deleteLater();
      }
      delete item;
    }
    if (!diffReady_) return;

    // Precompute intra-line word-diff highlights for adjacent - / + runs.
    QVector<QPair<int, int>> hl(diff_.rows.size(), {-1, -1});
    int i = 0;
    while (i < diff_.rows.size()) {
      if (diff_.rows[i].type != QLatin1Char('-')) { ++i; continue; }
      const int dStart = i;
      while (i < diff_.rows.size() && diff_.rows[i].type == QLatin1Char('-')) ++i;
      const int dCount = i - dStart;
      const int aStart = i;
      while (i < diff_.rows.size() && diff_.rows[i].type == QLatin1Char('+')) ++i;
      const int aCount = i - aStart;
      const int pairs = qMin(dCount, aCount);
      for (int k = 0; k < pairs; ++k) {
        const QString &oldS = diff_.rows[dStart + k].text;
        const QString &newS = diff_.rows[aStart + k].text;
        hl[dStart + k] = diffSpan(oldS, newS);
        hl[aStart + k] = diffSpan(newS, oldS);
      }
    }

    int renderedWidgets = 0;
    bool hitLimit = false;
    i = 0;
    while (i < diff_.rows.size()) {
      if (!visible_[i]) {
        const int gStart = i;
        while (i < diff_.rows.size() && !visible_[i]) ++i;
        const int gEnd = i;
        if (renderedWidgets >= renderLimit_) {
          hitLimit = true;
          break;
        }
        auto *gap = new HunkGapRow(gEnd - gStart, bodyHost_);
        gap->onExpandAll = [this, gStart, gEnd] {
          for (int k = gStart; k < gEnd; ++k) visible_[k] = true;
          visibleCount_ += gEnd - gStart;
          rebuildLines();
        };
        gap->onExpandTop = [this, gStart, gEnd](int n) {
          const int end = qMin(gEnd, gStart + n);
          for (int k = gStart; k < end; ++k) visible_[k] = true;
          visibleCount_ += end - gStart;
          rebuildLines();
        };
        gap->onExpandBottom = [this, gStart, gEnd](int n) {
          const int start = qMax(gStart, gEnd - n);
          for (int k = start; k < gEnd; ++k) visible_[k] = true;
          visibleCount_ += gEnd - start;
          rebuildLines();
        };
        bodyLayout_->addWidget(gap);
        gap->show();
        ++renderedWidgets;
        continue;
      }
      if (renderedWidgets >= renderLimit_) {
        hitLimit = true;
        break;
      }

      const DiffRow &row = diff_.rows[i];
      const int lineNo = row.type == QLatin1Char('-') ? row.oldNo : row.newNo;
      DiffCodeLine::Info info;
      info.lineNo = lineNo;
      info.type = row.type;
      info.text = row.text;
      info.hlStart = hl[i].first;
      info.hlEnd = hl[i].second;

      auto *lw = new DiffCodeLine(info, bodyHost_);
      const int rowIndex = i;
      lw->onCommentRequested = [this, rowIndex] {
        commentingRow_ = (commentingRow_ == rowIndex) ? -1 : rowIndex;
        rebuildLines();
      };
      lineWidgets_.append(lw);
      rowWidgets_.insert(rowIndex, lw);
      bodyLayout_->addWidget(lw);
      lw->show();
      ++renderedWidgets;

      // Existing comments anchored to this line
      for (const ReviewComment &c : comments_) {
        if (c.path == change_.path && c.lineNo == lineNo) {
          auto *card = new SavedCommentCard(c, bodyHost_);
          card->onDelete = [this, id = c.id] {
            if (onDeleteComment) onDeleteComment(id);
          };
          card->onSend = [this, c] {
            if (onSendComment) onSendComment(c);
          };
          bodyLayout_->addWidget(card);
        }
      }

      // Active inline comment box ("Leave a comment")
      if (commentingRow_ == rowIndex) {
        auto *box = new CommentEditorBox(lineNo, bodyHost_);
        box->onCancel = [this] {
          commentingRow_ = -1;
          rebuildLines();
        };
        box->onSubmit = [this, lineNo, code = row.text](const QString &text) {
          commentingRow_ = -1;
          if (onAddComment) onAddComment(change_.path, lineNo, code, text);
        };
        bodyLayout_->addWidget(box);
        QTimer::singleShot(0, box, [box] { box->focusEditor(); });
      }

      ++i;
    }

    if (hitLimit) {
      int remaining = 0;
      for (int k = i; k < diff_.rows.size(); ++k)
        if (visible_[k]) ++remaining;
      auto *more = new QPushButton(
          QStringLiteral("Show %1 more lines (%2 remaining)").arg(qMin(kChunkRows, remaining)).arg(remaining),
          bodyHost_);
      more->setObjectName(QStringLiteral("reviewShowMore"));
      more->setCursor(Qt::PointingHandCursor);
      more->setFont(uiFont(11, QFont::Medium));
      more->setFixedHeight(32);
      more->setStyleSheet(QStringLiteral("QPushButton { border: none; background: transparent; color: %1; }"
                                         "QPushButton:hover { color: %2; }")
                              .arg(theme().textSecondary.name(), theme().textPrimary.name()));
      connect(more, &QPushButton::clicked, this, [this] {
        renderLimit_ += kChunkRows;
        rebuildLines();
      });
      bodyLayout_->addWidget(more);
      more->show();
    }

    if (diff_.truncated) {
      auto *note = new QLabel(QStringLiteral("  Diff truncated for a very large file."), bodyHost_);
      note->setFixedHeight(26);
      note->setFont(uiFont(11));
      QPalette np;
      np.setColor(QPalette::WindowText, theme().textTertiary);
      note->setPalette(np);
      bodyLayout_->addWidget(note);
    }
  }

  Change change_;
  DiffRows diff_;
  bool diffReady_ = false;
  bool loading_ = false;
  QVector<bool> visible_;
  int visibleCount_ = 0;
  int renderLimit_ = kInitialRows;
  bool collapsed_ = false;
  bool commentsDirty_ = false;
  int commentingRow_ = -1;
  QVector<ReviewComment> comments_;
  QWidget *head_ = nullptr;
  QLabel *chevron_ = nullptr;
  QLabel *addLbl_ = nullptr;
  QLabel *delLbl_ = nullptr;
  QWidget *bodyHost_ = nullptr;
  QVBoxLayout *bodyLayout_ = nullptr;
  QWidget *loadingRow_ = nullptr;
  QVector<DiffCodeLine *> lineWidgets_;
  QHash<int, DiffCodeLine *> rowWidgets_;
};

// ------------------------------------------------------------ ReviewPanel
ReviewPanel::ReviewPanel(QWidget *parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("reviewPanel"));
  setFocusPolicy(Qt::ClickFocus);
  repaintOnThemeChange(this);

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);

  // ---- Top Review Toolbar
  toolbar_ = new QWidget(this);
  toolbar_->setObjectName(QStringLiteral("reviewToolbar"));
  toolbar_->setFixedHeight(42);
  toolbar_->setAutoFillBackground(true);
  auto *tl = new QHBoxLayout(toolbar_);
  tl->setContentsMargins(10, 0, 10, 0);
  tl->setSpacing(6);

  turnPill_ = new QWidget(toolbar_);
  turnPill_->setObjectName(QStringLiteral("reviewTurnPill"));
  turnPill_->setFixedHeight(26);
  turnPill_->setCursor(Qt::PointingHandCursor);
  auto *tpl = new QHBoxLayout(turnPill_);
  tpl->setContentsMargins(8, 0, 4, 0);
  tpl->setSpacing(6);
  turnTag_ = new QLabel(QStringLiteral("For Turn"), turnPill_);
  turnTag_->setFont(uiFont(11, QFont::DemiBold));
  tpl->addWidget(turnTag_);
  turnText_ = new QLabel(turnPill_);
  turnText_->setFont(uiFont(11));
  turnText_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  turnText_->setMaximumWidth(280);
  tpl->addWidget(turnText_, 1);
  turnClose_ = new IconButton(QStringLiteral("close"), 10, turnPill_);
  turnClose_->setFixedSize(24, 24);
  turnClose_->setRadius(4);
  turnClose_->setToolTip(QStringLiteral("Show all session changes"));
  connect(turnClose_, &QAbstractButton::clicked, this, [this] { applyForTurnFilter(!filterTurnOnly_); });
  tpl->addWidget(turnClose_);
  tl->addWidget(turnPill_, 1);

  // Primary "Commit ▾" split button
  commitGroup_ = new QWidget(toolbar_);
  commitGroup_->setFixedHeight(26);
  auto *cgl = new QHBoxLayout(commitGroup_);
  cgl->setContentsMargins(0, 0, 0, 0);
  cgl->setSpacing(0);
  commitBtn_ = new QPushButton(QStringLiteral("Commit"), commitGroup_);
  commitBtn_->setCursor(Qt::PointingHandCursor);
  commitBtn_->setFont(uiFont(11, QFont::DemiBold));
  commitBtn_->setFixedHeight(26);
  connect(commitBtn_, &QPushButton::clicked, this, [this] { runCommit(false); });
  commitDropBtn_ = new QPushButton(QStringLiteral("⌄"), commitGroup_);
  commitDropBtn_->setCursor(Qt::PointingHandCursor);
  commitDropBtn_->setFont(uiFont(11));
  commitDropBtn_->setFixedSize(24, 26);
  commitDropBtn_->setToolTip(QStringLiteral("Amend / Push"));
  commitDropBtn_->setAccessibleName(QStringLiteral("Commit options"));
  connect(commitDropBtn_, &QPushButton::clicked, this, [this] { showCommitMenu(); });
  cgl->addWidget(commitBtn_);
  cgl->addWidget(commitDropBtn_);
  tl->addWidget(commitGroup_);

  moreBtn_ = new IconButton(QStringLiteral("more"), 14, toolbar_);
  moreBtn_->setFixedSize(26, 26);
  moreBtn_->setRadius(6);
  moreBtn_->setToolTip(QStringLiteral("More review options"));
  connect(moreBtn_, &QAbstractButton::clicked, this, [this] { showMoreMenu(); });
  tl->addWidget(moreBtn_);

  searchBtn_ = new IconButton(QStringLiteral("search"), 13, toolbar_);
  searchBtn_->setFixedSize(26, 26);
  searchBtn_->setRadius(6);
  searchBtn_->setToolTip(QStringLiteral("Search in diff (Ctrl+F)"));
  connect(searchBtn_, &QAbstractButton::clicked, this, [this] { toggleSearch(!findBar_->isVisible()); });
  tl->addWidget(searchBtn_);

  filesBtn_ = new IconButton(QStringLiteral("list"), 14, toolbar_);
  filesBtn_->setFixedSize(26, 26);
  filesBtn_->setRadius(6);
  filesBtn_->setToolTip(QStringLiteral("Toggle Agent Edits list"));
  connect(filesBtn_, &QAbstractButton::clicked, this, [this] { toggleSidebar(!editsSidebar_->isVisible()); });
  tl->addWidget(filesBtn_);

  root->addWidget(toolbar_);

  // ---- Inline Find Bar
  findBar_ = new QWidget(this);
  findBar_->setFixedHeight(36);
  findBar_->setAutoFillBackground(true);
  auto *fl = new QHBoxLayout(findBar_);
  fl->setContentsMargins(10, 4, 10, 4);
  fl->setSpacing(4);

  findEdit_ = new QLineEdit(findBar_);
  findEdit_->setPlaceholderText(QStringLiteral("Find"));
  findEdit_->setFont(uiFont(12));
  findEdit_->setFixedHeight(26);
  connect(findEdit_, &QLineEdit::textChanged, this, [this] { runSearch(); });
  connect(findEdit_, &QLineEdit::returnPressed, this, [this] { jumpSearch(1); });
  fl->addWidget(findEdit_, 1);

  const auto makeOptBtn = [this](const QString &text, const QString &tip, bool &flag) {
    auto *b = new QPushButton(text, findBar_);
    b->setCheckable(true);
    b->setCursor(Qt::PointingHandCursor);
    b->setFont(codeFont(10));
    b->setFixedSize(24, 24);
    b->setToolTip(tip);
    b->setAccessibleName(tip);
    connect(b, &QPushButton::toggled, this, [this, &flag](bool on) {
      flag = on;
      runSearch();
    });
    return b;
  };
  caseBtn_ = makeOptBtn(QStringLiteral("Aa"), QStringLiteral("Match case"), matchCase_);
  wordBtn_ = makeOptBtn(QStringLiteral("ab"), QStringLiteral("Whole word"), wholeWord_);
  regexBtn_ = makeOptBtn(QStringLiteral(".*"), QStringLiteral("Regular expression"), useRegex_);
  fl->addWidget(caseBtn_);
  fl->addWidget(wordBtn_);
  fl->addWidget(regexBtn_);

  findCount_ = new QLabel(QStringLiteral("No Results"), findBar_);
  findCount_->setObjectName(QStringLiteral("reviewFindCount"));
  findCount_->setFont(uiFont(11));
  findCount_->setMinimumWidth(62);
  findCount_->setAlignment(Qt::AlignCenter);
  fl->addWidget(findCount_);

  auto *prevBtn = new IconButton(QStringLiteral("chevron-up"), 12, findBar_);
  prevBtn->setFixedSize(24, 24);
  prevBtn->setRadius(5);
  prevBtn->setToolTip(QStringLiteral("Previous match"));
  prevBtn->setAccessibleName(QStringLiteral("Previous match"));
  connect(prevBtn, &QAbstractButton::clicked, this, [this] { jumpSearch(-1); });
  auto *nextBtn = new IconButton(QStringLiteral("chevron-down"), 12, findBar_);
  nextBtn->setFixedSize(24, 24);
  nextBtn->setRadius(5);
  nextBtn->setToolTip(QStringLiteral("Next match"));
  nextBtn->setAccessibleName(QStringLiteral("Next match"));
  connect(nextBtn, &QAbstractButton::clicked, this, [this] { jumpSearch(1); });
  auto *closeFind = new IconButton(QStringLiteral("close"), 11, findBar_);
  closeFind->setFixedSize(24, 24);
  closeFind->setRadius(5);
  closeFind->setToolTip(QStringLiteral("Close find bar"));
  closeFind->setAccessibleName(QStringLiteral("Close find bar"));
  connect(closeFind, &QAbstractButton::clicked, this, [this] { toggleSearch(false); });
  fl->addWidget(prevBtn);
  fl->addWidget(nextBtn);
  fl->addWidget(closeFind);

  findBar_->hide();
  root->addWidget(findBar_);

  // ---- Main Body (diff stack + toggleable "Agent Edits" sidebar)
  auto *bodySplitter = new QSplitter(Qt::Horizontal, this);
  bodySplitter->setHandleWidth(1);
  bodySplitter->setChildrenCollapsible(false);

  scroll_ = new QScrollArea(bodySplitter);
  scroll_->setWidgetResizable(true);
  scroll_->setFrameShape(QFrame::NoFrame);
  scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  scroll_->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  sectionsHost_ = new QWidget(scroll_);
  sectionsLayout_ = new QVBoxLayout(sectionsHost_);
  sectionsLayout_->setContentsMargins(0, 0, 0, 24);
  sectionsLayout_->setSpacing(0);
  sectionsLayout_->addStretch(1);
  scroll_->setWidget(sectionsHost_);
  sectionsHost_->setAutoFillBackground(false);
  bodySplitter->addWidget(scroll_);

  editsSidebar_ = new QWidget(bodySplitter);
  editsSidebar_->setFixedWidth(188);
  editsSidebar_->setAutoFillBackground(true);
  auto *esl = new QVBoxLayout(editsSidebar_);
  esl->setContentsMargins(8, 10, 8, 10);
  esl->setSpacing(4);
  auto *esTitle = new QLabel(QStringLiteral("Agent Edits"), editsSidebar_);
  esTitle->setFont(uiFont(11, QFont::DemiBold));
  esl->addWidget(esTitle);
  auto *esListHost = new QWidget(editsSidebar_);
  editsLayout_ = new QVBoxLayout(esListHost);
  editsLayout_->setContentsMargins(0, 4, 0, 0);
  editsLayout_->setSpacing(2);
  editsLayout_->addStretch(1);
  esl->addWidget(esListHost, 1);
  editsSidebar_->hide();
  bodySplitter->addWidget(editsSidebar_);

  root->addWidget(bodySplitter, 1);

  updateToolbarTheme();
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
    updateToolbarTheme();
    rebuildView();
  });
}

void ReviewPanel::updateToolbarTheme()
{
  const Theme &t = theme();
  const bool glass = backdrop::active();
  toolbar_->setAutoFillBackground(!glass);
  QPalette tp;
  const QColor tbBg = glass ? QColor(Qt::transparent) : t.bgSubtle;
  tp.setColor(QPalette::Window, tbBg);
  tp.setColor(QPalette::Base, tbBg);
  toolbar_->setPalette(tp);
  toolbar_->setStyleSheet(glass
                              ? QString()
                              : QStringLiteral("QWidget#reviewToolbar { border-bottom: 1px solid %1; }")
                                    .arg(t.borderTertiary.name()));

  turnPill_->setStyleSheet(
      glass
          ? QStringLiteral("QWidget#reviewTurnPill { background: %1; border: none; border-radius: 6px; }")
                .arg(glassInk(14))
          : QStringLiteral("QWidget#reviewTurnPill { background: %1; border: 1px solid %2; border-radius: 6px; }")
                .arg(t.bgContainer.name(), t.borderSecondary.name()));
  QPalette tagP;
  tagP.setColor(QPalette::WindowText, t.textPrimary);
  turnTag_->setPalette(tagP);
  QPalette txtP;
  txtP.setColor(QPalette::WindowText, t.textTertiary);
  turnText_->setPalette(txtP);

  const QColor commitBg = glass ? backdrop::accent() : t.info;
  const QColor commitHover = glass ? backdrop::accent().lighter(115) : t.primaryHover;
  commitBtn_->setStyleSheet(
      QStringLiteral("QPushButton { background: %1; color: %2; border: none; padding: 0 11px;"
                     " border-top-left-radius: 6px; border-bottom-left-radius: 6px; }"
                     "QPushButton:hover { background: %3; }")
          .arg(commitBg.name(), t.primaryFg.name(), commitHover.name()));
  commitDropBtn_->setStyleSheet(
      QStringLiteral("QPushButton { background: %1; color: %2; border: none;"
                     " border-left: 1px solid rgba(0,0,0,0.2); border-top-right-radius: 6px;"
                     " border-bottom-right-radius: 6px; }"
                     "QPushButton:hover { background: %3; }")
          .arg(commitBg.name(), t.primaryFg.name(), commitHover.name()));

  findBar_->setAutoFillBackground(!glass);
  QPalette fp;
  fp.setColor(QPalette::Window, glass ? QColor(Qt::transparent) : t.bgContainer);
  findBar_->setPalette(fp);
  findBar_->setStyleSheet(glass
                              ? QString()
                              : QStringLiteral("border-bottom: 1px solid %1;").arg(t.borderTertiary.name()));
  findEdit_->setStyleSheet(
      glass
          ? QStringLiteral("QLineEdit { background: %1; color: %2; border: none; border-radius: 5px; padding: 0 6px; }"
                           "QLineEdit:focus { border: 1px solid %3; }")
                .arg(glassInk(18), glassInk(235), t.accent.name())
          : QStringLiteral("QLineEdit { background: %1; color: %2; border: 1px solid %3; border-radius: 5px; padding: 0 6px; }"
                           "QLineEdit:focus { border-color: %4; }")
                .arg(t.bgInset.name(), t.textPrimary.name(),
                     t.borderSecondary.name(), t.accent.name()));
  const QString optCss = glass
      ? QStringLiteral(
            "QPushButton { background: transparent; color: %1; border: none; border-radius: 4px; }"
            "QPushButton:checked { background: %2; color: %3; }"
            "QPushButton:hover { background: %4; }")
            .arg(glassInk(166), glassInk(22), t.accent.name(), glassInk(12))
      : QStringLiteral(
            "QPushButton { background: transparent; color: %1; border: 1px solid transparent; border-radius: 4px; }"
            "QPushButton:checked { background: %2; color: %3; border-color: %4; }"
            "QPushButton:hover { background: %5; }")
            .arg(t.textTertiary.name(), t.bgActive.name(), t.accent.name(),
                 t.borderStrong.name(), t.bgHover.name(QColor::HexArgb));
  caseBtn_->setStyleSheet(optCss);
  wordBtn_->setStyleSheet(optCss);
  regexBtn_->setStyleSheet(optCss);
  QPalette fc;
  fc.setColor(QPalette::WindowText, t.textMuted);
  findCount_->setPalette(fc);

  editsSidebar_->setAutoFillBackground(!glass);
  QPalette sp;
  sp.setColor(QPalette::Window, glass ? QColor(Qt::transparent) : t.bgSubtle);
  editsSidebar_->setPalette(sp);
  editsSidebar_->setStyleSheet(glass
                                   ? QString()
                                   : QStringLiteral("border-left: 1px solid %1;").arg(t.borderTertiary.name()));

  QPalette scrP = scroll_->palette();
  const QColor scrBg = glass ? QColor(Qt::transparent) : t.bgBase;
  scrP.setColor(QPalette::Window, scrBg);
  scrP.setColor(QPalette::Base, scrBg);
  scroll_->setPalette(scrP);
  scroll_->viewport()->setAutoFillBackground(!glass);
  sectionsHost_->setAutoFillBackground(!glass);
  sectionsHost_->setStyleSheet(QStringLiteral("background: %1;")
                                   .arg(glass ? QStringLiteral("transparent") : t.bgBase.name()));
}

void ReviewPanel::setWorkspace(const QString &root)
{
  workspace_ = root;
}

void ReviewPanel::setChanges(const QVector<Change> &allChanges,
                             const QVector<Change> &turnChanges,
                             const QString &turnLabel,
                             const QString &focusPath)
{
  allChanges_ = allChanges;
  turnChanges_ = turnChanges;
  turnLabel_ = turnLabel;
  filterTurnOnly_ = !turnChanges_.isEmpty();
  pendingFocusPath_ = focusPath;
  turnTag_->setText(filterTurnOnly_ ? QStringLiteral("For Turn") : QStringLiteral("All Changes"));
  turnText_->setText(filterTurnOnly_ ? turnLabel_.simplified() : QStringLiteral("%1 file%2").arg(allChanges_.size()).arg(allChanges_.size() == 1 ? QString() : QStringLiteral("s")));
  turnClose_->setVisible(!turnChanges_.isEmpty());
  rebuildView();
  if (!focusPath.isEmpty()) {
    QTimer::singleShot(0, this, [this, focusPath] { focusFile(focusPath); });
  }
}

void ReviewPanel::applyForTurnFilter(bool onlyTurn)
{
  if (turnChanges_.isEmpty()) return;
  filterTurnOnly_ = onlyTurn;
  turnTag_->setText(filterTurnOnly_ ? QStringLiteral("For Turn") : QStringLiteral("All Changes"));
  turnText_->setText(filterTurnOnly_
                         ? turnLabel_.simplified()
                         : QStringLiteral("%1 file%2").arg(allChanges_.size()).arg(allChanges_.size() == 1 ? QString() : QStringLiteral("s")));
  turnClose_->setToolTip(filterTurnOnly_ ? QStringLiteral("Show all session changes") : QStringLiteral("Filter to this turn"));
  rebuildView();
}

void ReviewPanel::rebuildView()
{
  sections_.clear();
  while (sectionsLayout_->count() > 1) {
    QLayoutItem *item = sectionsLayout_->takeAt(0);
    if (QWidget *w = item->widget()) {
      w->hide();
      w->deleteLater();
    }
    delete item;
  }

  const QVector<Change> &list = filterTurnOnly_ ? turnChanges_ : allChanges_;
  if (list.isEmpty()) {
    pendingFocusPath_.clear();
    auto *empty = new QLabel(QStringLiteral("No changes to review."), sectionsHost_);
    empty->setAlignment(Qt::AlignCenter);
    empty->setFont(uiFont(12));
    empty->setContentsMargins(0, 60, 0, 0);
    QPalette ep;
    ep.setColor(QPalette::WindowText, theme().textMuted);
    empty->setPalette(ep);
    sectionsLayout_->insertWidget(0, empty);
    rebuildSidebar();
    return;
  }

  const QString focusPath = pendingFocusPath_;
  pendingFocusPath_.clear();
  bool hasFocus = false;
  if (!focusPath.isEmpty()) {
    for (const Change &ch : list) {
      if (ch.path == focusPath) { hasFocus = true; break; }
    }
  }
  for (const Change &ch : list) {
    const bool collapsed = hasFocus ? (ch.path != focusPath) : collapsedPaths_.contains(ch.path);
    auto *sec = new FileSectionWidget(ch, collapsed, comments_, sectionsHost_);
    sec->onToggleCollapsed = [this](const QString &path, bool collapsed) {
      if (collapsed) collapsedPaths_.insert(path);
      else collapsedPaths_.remove(path);
    };
    sec->onAddComment = [this](const QString &path, int lineNo, const QString &code, const QString &text) {
      addComment(path, lineNo, code, text);
    };
    sec->onDeleteComment = [this](const QString &id) { deleteComment(id); };
    sec->onSendComment = [this](const ReviewComment &c) { sendCommentToChat(c); };
    sec->onDiffReady = [this]() {
      if (findBar_->isVisible() && !findEdit_->text().isEmpty()) runSearch();
    };
    sections_.append(sec);
    sectionsLayout_->insertWidget(sectionsLayout_->count() - 1, sec);
    sec->show();
  }
  rebuildSidebar();
  if (findBar_->isVisible() && !findEdit_->text().isEmpty()) runSearch();
  if (hasFocus) focusFile(focusPath);
}

void ReviewPanel::rebuildSidebar()
{
  while (editsLayout_->count() > 1) {
    QLayoutItem *item = editsLayout_->takeAt(0);
    if (QWidget *w = item->widget()) w->deleteLater();
    delete item;
  }
  const Theme &t = theme();
  const QVector<Change> &list = filterTurnOnly_ ? turnChanges_ : allChanges_;
  for (const Change &ch : list) {
    auto *row = new QPushButton(editsSidebar_);
    row->setFlat(true);
    row->setCursor(Qt::PointingHandCursor);
    row->setFixedHeight(28);
    auto *rl = new QHBoxLayout(row);
    rl->setContentsMargins(6, 0, 6, 0);
    rl->setSpacing(6);
    const FileBadge badge = badgeForPath(ch.path, t);
    if (!badge.label.isEmpty()) {
      auto *b = new QLabel(badge.label, row);
      b->setFont(codeFont(9.5));
      b->setFixedWidth(20);
      QPalette bp;
      bp.setColor(QPalette::WindowText, badge.color);
      b->setPalette(bp);
      rl->addWidget(b);
    }
    const QFileInfo fi(ch.path);
    auto *lbl = new QLabel(fi.fileName().isEmpty() ? ch.path : fi.fileName(), row);
    lbl->setFont(uiFont(11, QFont::Medium));
    QPalette lp;
    lp.setColor(QPalette::WindowText, t.textPrimary);
    lbl->setPalette(lp);
    lbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    rl->addWidget(lbl, 1);
    row->setToolTip(ch.path);
    row->setStyleSheet(QStringLiteral("QPushButton { border: none; border-radius: 5px; background: transparent; }"
                                      "QPushButton:hover { background: %1; }")
                           .arg(backdrop::active() ? glassInk(26) : t.bgHover.name(QColor::HexArgb)));
    connect(row, &QPushButton::clicked, this, [this, p = ch.path] { focusFile(p); });
    editsLayout_->insertWidget(editsLayout_->count() - 1, row);
  }
}

void ReviewPanel::focusFile(const QString &path)
{
  for (FileSectionWidget *sec : sections_) {
    if (sec->path() == path) {
      sec->setCollapsed(false);
      scroll_->ensureWidgetVisible(sec, 0, 20);
      QPointer<FileSectionWidget> guard(sec);
      QTimer::singleShot(0, this, [this, guard]() {
        if (guard && sections_.contains(guard.data())) scroll_->ensureWidgetVisible(guard.data(), 0, 20);
      });
      break;
    }
  }
}

void ReviewPanel::toggleSearch(bool open)
{
  findBar_->setVisible(open);
  if (open) {
    findEdit_->setFocus();
    findEdit_->selectAll();
    runSearch();
  } else {
    for (FileSectionWidget *sec : sections_) sec->clearSearchHighlights();
    searchHits_.clear();
    searchIndex_ = -1;
    findCount_->setText(QStringLiteral("No Results"));
  }
}

void ReviewPanel::toggleSidebar(bool open)
{
  editsSidebar_->setVisible(open);
}

void ReviewPanel::runSearch()
{
  for (FileSectionWidget *sec : sections_) sec->clearSearchHighlights();
  searchHits_.clear();
  searchIndex_ = -1;

  const QString query = findEdit_->text();
  if (query.isEmpty()) {
    findCount_->setText(QStringLiteral("No Results"));
    return;
  }

  QRegularExpression rx;
  if (useRegex_) {
    rx = QRegularExpression(query, matchCase_ ? QRegularExpression::NoPatternOption
                                              : QRegularExpression::CaseInsensitiveOption);
  } else {
    QString pattern = QRegularExpression::escape(query);
    if (wholeWord_) pattern = QStringLiteral("\\b") + pattern + QStringLiteral("\\b");
    rx = QRegularExpression(pattern, matchCase_ ? QRegularExpression::NoPatternOption
                                                : QRegularExpression::CaseInsensitiveOption);
  }
  if (!rx.isValid()) {
    findCount_->setText(QStringLiteral("Invalid"));
    return;
  }

  bool anyPending = false;
  for (FileSectionWidget *sec : sections_) {
    if (!sec->diffReady()) {
      sec->ensureDiffLoaded();
      anyPending = true;
      continue;
    }
    const DiffRows &rows = sec->diff();
    for (int i = 0; i < rows.rows.size(); ++i) {
      if (!sec->isRowVisible(i)) continue;
      const auto m = rx.match(rows.rows[i].text);
      if (m.hasMatch()) {
        searchHits_.append({sec, i, int(m.capturedStart(0)), int(m.capturedLength(0))});
      }
    }
  }

  if (searchHits_.isEmpty()) {
    findCount_->setText(anyPending ? QStringLiteral("Searching…") : QStringLiteral("No Results"));
    return;
  }
  searchIndex_ = 0;
  jumpSearch(0);
}

void ReviewPanel::jumpSearch(int delta)
{
  if (searchHits_.isEmpty()) return;
  if (searchIndex_ >= 0 && searchIndex_ < searchHits_.size()) {
    const SearchHit &prev = searchHits_[searchIndex_];
    prev.section->setSearchHighlight(prev.rowIndex, prev.start, prev.len, false);
  }
  searchIndex_ = (searchIndex_ + delta + int(searchHits_.size())) % int(searchHits_.size());
  const SearchHit &hit = searchHits_[searchIndex_];
  hit.section->setCollapsed(false);
  hit.section->revealRow(hit.rowIndex);
  hit.section->setSearchHighlight(hit.rowIndex, hit.start, hit.len, true);
  if (DiffCodeLine *target = hit.section->lineForRow(hit.rowIndex)) {
    scroll_->ensureWidgetVisible(target, 0, 60);
    QPointer<DiffCodeLine> guard(target);
    QTimer::singleShot(0, this, [this, guard]() {
      if (guard) scroll_->ensureWidgetVisible(guard.data(), 0, 60);
    });
  }
  findCount_->setText(QStringLiteral("%1 of %2").arg(searchIndex_ + 1).arg(searchHits_.size()));
}

void ReviewPanel::showCommitMenu()
{
  const QPoint pos = commitGroup_->mapToGlobal(QPoint(0, commitGroup_->height() + 4));
  QVector<GlassMenuItem> items;
  GlassMenuItem amendItem;
  amendItem.label = QStringLiteral("Amend");
  amendItem.onSelect = [this] { runCommit(true); };
  GlassMenuItem pushItem;
  pushItem.label = QStringLiteral("Push");
  pushItem.onSelect = [this] { runPush(); };
  items << amendItem << pushItem;
  showGlassMenu(this, items, pos, QStringLiteral("Commit"));
}

void ReviewPanel::runCommit(bool amend)
{
  if (workspace_.isEmpty()) {
    emit toastRequested(QStringLiteral("No workspace open"), true);
    return;
  }
  bool ok = false;
  const QString msg = glassGetText(
      this, amend ? QStringLiteral("Amend Commit") : QStringLiteral("Commit Changes"),
      QStringLiteral("Commit message"), QString(), &ok);
  if (!ok || msg.trimmed().isEmpty()) return;

  int code = 0;
  runGit(workspace_, {QStringLiteral("add"), QStringLiteral("-A")}, &code);
  QStringList args{QStringLiteral("commit")};
  if (amend) args.append(QStringLiteral("--amend"));
  args << QStringLiteral("-m") << msg.trimmed();
  const QString out = runGit(workspace_, args, &code);
  emit toastRequested(out.isEmpty() ? QStringLiteral("Committed changes") : out.section(QLatin1Char('\n'), 0, 0),
                      code != 0);
}

void ReviewPanel::runPush()
{
  if (workspace_.isEmpty()) {
    emit toastRequested(QStringLiteral("No workspace open"), true);
    return;
  }
  int code = 0;
  const QString out = runGit(workspace_, {QStringLiteral("push")}, &code);
  emit toastRequested(out.isEmpty() ? QStringLiteral("Pushed to remote") : out.section(QLatin1Char('\n'), 0, 0),
                      code != 0);
}

void ReviewPanel::showMoreMenu()
{
  const QPoint pos = moreBtn_->mapToGlobal(QPoint(0, moreBtn_->height() + 4));
  QVector<GlassMenuItem> items;
  GlassMenuItem expandItem;
  expandItem.label = QStringLiteral("Expand all files");
  expandItem.onSelect = [this] { setAllCollapsed(false); };
  GlassMenuItem collapseItem;
  collapseItem.label = QStringLiteral("Collapse all files");
  collapseItem.onSelect = [this] { setAllCollapsed(true); };
  GlassMenuItem copyItem;
  copyItem.label = QStringLiteral("Copy unified diff");
  copyItem.onSelect = [this] { copyAllDiff(); };
  items << expandItem << collapseItem << GlassMenuItem::separator() << copyItem;
  showGlassMenu(this, items, pos, QStringLiteral("Review actions"));
}

void ReviewPanel::setAllCollapsed(bool collapsed)
{
  for (FileSectionWidget *sec : sections_) sec->setCollapsed(collapsed);
}

void ReviewPanel::copyAllDiff()
{
  const QVector<Change> &list = filterTurnOnly_ ? turnChanges_ : allChanges_;
  QStringList chunks;
  for (const Change &ch : list) {
    chunks.append(QStringLiteral("--- a/%1\n+++ b/%1\n%2")
                      .arg(ch.path, unifiedDiff(ch.before, ch.after).join(QLatin1Char('\n'))));
  }
  QApplication::clipboard()->setText(chunks.join(QStringLiteral("\n\n")));
  emit toastRequested(QStringLiteral("Copied unified diff"), false);
}

void ReviewPanel::addComment(const QString &path, int lineNo, const QString &lineCode, const QString &text)
{
  ReviewComment c;
  c.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  c.path = path;
  c.lineNo = lineNo;
  c.lineCode = lineCode;
  c.text = text;
  comments_.append(c);
  for (FileSectionWidget *sec : sections_) {
    if (sec->path() == path) sec->setComments(comments_);
  }
}

void ReviewPanel::deleteComment(const QString &id)
{
  for (int i = 0; i < comments_.size(); ++i) {
    if (comments_[i].id == id) {
      const QString path = comments_[i].path;
      comments_.removeAt(i);
      for (FileSectionWidget *sec : sections_) {
        if (sec->path() == path) sec->setComments(comments_);
      }
      break;
    }
  }
}

void ReviewPanel::sendCommentToChat(const ReviewComment &comment)
{
  const QString prompt = QStringLiteral("Review comment on `%1:%2`:\n```\n%3\n```\n%4")
                             .arg(comment.path)
                             .arg(comment.lineNo)
                             .arg(comment.lineCode.trimmed(), comment.text);
  emit sendCommentRequested(prompt);
}

void ReviewPanel::keyPressEvent(QKeyEvent *event)
{
  if (event->modifiers().testFlag(Qt::ControlModifier) && event->key() == Qt::Key_F) {
    toggleSearch(true);
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_Escape && findBar_->isVisible()) {
    toggleSearch(false);
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

} // namespace lazycoder

#include "ui/previewpanel.h"

#include <QShowEvent>

#ifdef LAZYCODER_WEBENGINE
#include <QWebEngineHistory>
#include <QWebEngineProfile>
#include <QWebEngineView>
#endif

#include <functional>

#include "ui/filepreview.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "ui/icons.h"
#include "ui/markdown.h"
#include "ui/widgets.h"

#include <QDesktopServices>
#include <QLibraryInfo>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>
#include <QRegularExpression>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTabBar>
#include <QTextEdit>
#include <QUrl>
#include <QImageReader>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QVBoxLayout>

namespace lazycoder {

namespace {

bool isUrl(const QString &target)
{
  return target.startsWith(QStringLiteral("http://")) || target.startsWith(QStringLiteral("https://"));
}

bool isImage(const QString &path)
{
  static const QStringList suffixes{
      QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("webp"),
      QStringLiteral("gif"), QStringLiteral("bmp"), QStringLiteral("ico"),
  };
  return suffixes.contains(QFileInfo(path).suffix().toLower());
}

bool isMarkdown(const QString &path)
{
  const QString suffix = QFileInfo(path).suffix().toLower();
  return suffix == QStringLiteral("md") || suffix == QStringLiteral("markdown");
}

bool isHtml(const QString &path)
{
  const QString suffix = QFileInfo(path).suffix().toLower();
  return suffix == QStringLiteral("html") || suffix == QStringLiteral("htm");
}

QString decodeEntities(QString text)
{
  static const QHash<QString, QString> named{
      {QStringLiteral("amp"), QStringLiteral("&")}, {QStringLiteral("lt"), QStringLiteral("<")},
      {QStringLiteral("gt"), QStringLiteral(">")}, {QStringLiteral("quot"), QStringLiteral("\"")},
      {QStringLiteral("apos"), QStringLiteral("'")}, {QStringLiteral("nbsp"), QStringLiteral(" ")},
      {QStringLiteral("mdash"), QStringLiteral("\u2014")}, {QStringLiteral("ndash"), QStringLiteral("\u2013")},
      {QStringLiteral("hellip"), QStringLiteral("\u2026")}, {QStringLiteral("copy"), QStringLiteral("\u00a9")},
      {QStringLiteral("rarr"), QStringLiteral("\u2192")}, {QStringLiteral("larr"), QStringLiteral("\u2190")},
  };
  static const QRegularExpression decimal(QStringLiteral("&#(\\d+);"));
  static const QRegularExpression hexadecimal(QStringLiteral("&#x([0-9a-fA-F]+);"));
  auto decimalMatch = decimal.globalMatch(text);
  QString replaced;
  int last = 0;
  while (decimalMatch.hasNext()) {
    const auto match = decimalMatch.next();
    replaced += text.mid(last, int(match.capturedStart()) - last);
    replaced += QChar(uint(match.captured(1).toUInt()));
    last = int(match.capturedEnd());
  }
  replaced += text.mid(last);
  text = replaced;
  replaced.clear();
  last = 0;
  auto hexMatch = hexadecimal.globalMatch(text);
  while (hexMatch.hasNext()) {
    const auto match = hexMatch.next();
    replaced += text.mid(last, int(match.capturedStart()) - last);
    replaced += QChar(uint(match.captured(1).toUInt(nullptr, 16)));
    last = int(match.capturedEnd());
  }
  replaced += text.mid(last);
  text = replaced;
  for (auto it = named.constBegin(); it != named.constEnd(); ++it) {
    text.replace(QLatin1Char('&') + it.key() + QLatin1Char(';'), it.value());
  }
  return text;
}

// Minimal native HTML reader for local files: headings, paragraphs, lists,
// quotes, pre blocks, bold/italic/code and links. It never executes scripts and
// is not a browser engine - it renders the document's text structure.
void renderHtml(QTextDocument *document, const QString &html)
{
  QString source = html;
  const auto strip = [&source](const QString &pattern) {
    source.remove(QRegularExpression(pattern, QRegularExpression::DotMatchesEverythingOption
                                              | QRegularExpression::CaseInsensitiveOption));
  };
  strip(QStringLiteral("<head[^>]*>.*?</head>"));
  strip(QStringLiteral("<script[^>]*>.*?</script>"));
  strip(QStringLiteral("<style[^>]*>.*?</style>"));
  strip(QStringLiteral("<!--.*?-->"));

  const Theme &t = theme();
  document->clear();
  document->setDefaultFont(uiFont(13));
  document->setDocumentMargin(10);
  QTextCursor cursor(document);

  QTextCharFormat base;
  base.setFont(uiFont(13));
  base.setForeground(t.textPrimary);
  QTextCharFormat current = base;
  QVector<QTextCharFormat> stack;
  bool firstBlock = true;
  bool inPre = false;

  const auto paragraphFormat = [](int top, int bottom, int left = 0) {
    QTextBlockFormat format;
    format.setTopMargin(top);
    format.setBottomMargin(bottom);
    format.setLeftMargin(left);
    format.setLineHeight(140, QTextBlockFormat::ProportionalHeight);
    return format;
  };
  const auto startBlock = [&](const QTextBlockFormat &format) {
    if (firstBlock) {
      cursor.setBlockFormat(format);
      firstBlock = false;
    } else {
      cursor.insertBlock(format);
    }
    current = base;
    stack.clear();
  };
  const auto appendText = [&](const QString &raw) {
    QString text = decodeEntities(raw);
    if (!inPre) text = text.simplified() + (text.endsWith(QLatin1Char(' ')) ? QStringLiteral(" ") : QString());
    if (text.isEmpty()) return;
    cursor.setCharFormat(current);
    cursor.insertText(text);
  };

  static const QRegularExpression tagExpression(QStringLiteral("<[^>]*>"));
  static const QRegularExpression nameExpression(QStringLiteral("^</?\\s*([a-zA-Z0-9]+)"));
  static const QRegularExpression hrefExpression(QStringLiteral("href\\s*=\\s*[\"']([^\"']+)[\"']"),
                                                 QRegularExpression::CaseInsensitiveOption);

  int index = 0;
  while (index < source.size()) {
    const QRegularExpressionMatch match = tagExpression.match(source, index);
    const int tagStart = match.hasMatch() ? int(match.capturedStart()) : int(source.size());
    if (tagStart > index) appendText(source.mid(index, tagStart - index));
    if (!match.hasMatch()) break;
    const QString tag = match.captured(0);
    index = int(match.capturedEnd());
    const QRegularExpressionMatch nameMatch = nameExpression.match(tag);
    if (!nameMatch.hasMatch()) continue;
    const QString name = nameMatch.captured(1).toLower();
    const bool closing = tag.startsWith(QStringLiteral("</"));

    if (name == QStringLiteral("br") || name == QStringLiteral("hr")) {
      if (name == QStringLiteral("hr")) {
        startBlock(paragraphFormat(8, 8));
        QTextCharFormat rule;
        rule.setForeground(t.border);
        cursor.setCharFormat(rule);
        cursor.insertText(QString(40, QChar(0x2500)));
      } else {
        cursor.insertBlock(paragraphFormat(0, 0));
      }
      continue;
    }
    if (!closing) {
      if (name == QStringLiteral("p") || name == QStringLiteral("div") || name == QStringLiteral("section")
          || name == QStringLiteral("article") || name == QStringLiteral("main")
          || name == QStringLiteral("header") || name == QStringLiteral("footer")) {
        startBlock(paragraphFormat(0, 7));
      } else if (name == QStringLiteral("h1") || name == QStringLiteral("h2") || name == QStringLiteral("h3")
                 || name == QStringLiteral("h4") || name == QStringLiteral("h5") || name == QStringLiteral("h6")) {
        const int level = name.mid(1).toInt();
        const double sizes[] = {0, 24, 20, 17, 15, 13.5, 13};
        startBlock(paragraphFormat(12, 6));
        current.setFont(uiFont(int(sizes[qBound(1, level, 6)]), QFont::DemiBold));
      } else if (name == QStringLiteral("ul") || name == QStringLiteral("ol")) {
        startBlock(paragraphFormat(2, 2, 8));
      } else if (name == QStringLiteral("li")) {
        startBlock(paragraphFormat(0, 3, 14));
        QTextCharFormat marker = current;
        marker.setForeground(t.textTertiary);
        cursor.setCharFormat(marker);
        cursor.insertText(QStringLiteral("•  "));
      } else if (name == QStringLiteral("blockquote")) {
        startBlock(paragraphFormat(4, 6, 12));
        current.setForeground(t.textSecondary);
      } else if (name == QStringLiteral("pre")) {
        startBlock(paragraphFormat(6, 8, 10));
        current.setFont(codeFont(11));
        current.setBackground(t.codeBg);
        inPre = true;
      } else if (name == QStringLiteral("b") || name == QStringLiteral("strong")) {
        stack.append(current);
        current.setFontWeight(QFont::DemiBold);
      } else if (name == QStringLiteral("i") || name == QStringLiteral("em")) {
        stack.append(current);
        current.setFontItalic(true);
      } else if (name == QStringLiteral("code") || name == QStringLiteral("kbd") || name == QStringLiteral("samp")) {
        stack.append(current);
        current.setFont(codeFont(11.5));
        current.setBackground(t.codeBg);
      } else if (name == QStringLiteral("a")) {
        stack.append(current);
        const auto href = hrefExpression.match(tag);
        current.setAnchor(true);
        current.setAnchorHref(href.hasMatch() ? href.captured(1) : QString());
        current.setForeground(t.info);
        current.setFontUnderline(true);
      } else if (name == QStringLiteral("br")) {
        cursor.insertText(QStringLiteral("\n"));
      }
      continue;
    }

    // Closing tags.
    if (name == QStringLiteral("pre")) inPre = false;
    if (name == QStringLiteral("b") || name == QStringLiteral("strong") || name == QStringLiteral("i")
        || name == QStringLiteral("em") || name == QStringLiteral("code") || name == QStringLiteral("a")
        || name == QStringLiteral("kbd") || name == QStringLiteral("samp")) {
      if (!stack.isEmpty()) current = stack.takeLast();
    }
  }
}

} // namespace

PreviewPanel::PreviewPanel(QWidget *parent) : QWidget(parent)
{
  // .preview: 44% width, min 340, max 780 (48%/300px at <=1180px windows);
  // MainWindow sets the concrete width from the window size.
  setMinimumWidth(300);
  setMaximumWidth(780);
  repaintOnThemeChange(this);

  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  // Head.
  auto *head = new QWidget(this);
  auto *headLayout = new QHBoxLayout(head);
  headLayout->setContentsMargins(12, 6, 6, 4);
  headLayout->setSpacing(4);
  auto *glyph = new QLabel(head);
  glyph->setPixmap(iconPixmap(QStringLiteral("monitor"), 13, theme().textSecondary));
  headLayout->addWidget(glyph);
  auto *title = new QLabel(QStringLiteral("Live preview"), head);
  title->setFont(uiFont(12, QFont::Medium));
  QPalette titlePalette;
  titlePalette.setColor(QPalette::WindowText, theme().textSecondary);
  title->setPalette(titlePalette);
  headLayout->addWidget(title, 1);
  auto *external = new IconButton(QStringLiteral("external"), 12, head);
  external->setFixedSize(24, 24);
  external->setToolTip(QStringLiteral("Open the current target in the default browser"));
  connect(external, &QAbstractButton::clicked, this, [this] {
    if (tabs_.isEmpty()) return;
    const QString target = tabs_[activeTab_].target;
    if (target.isEmpty()) return;
    const QString resolved = resolve(target);
    QDesktopServices::openUrl(isUrl(target) ? QUrl(target)
                                            : QUrl::fromLocalFile(resolved.isEmpty() ? target : resolved));
  });
  headLayout->addWidget(external);
  auto *close = new IconButton(QStringLiteral("close"), 12, head);
  close->setFixedSize(24, 24);
  close->setToolTip(QStringLiteral("Close preview"));
  connect(close, &QAbstractButton::clicked, this, &PreviewPanel::closeRequested);
  headLayout->addWidget(close);
  outer->addWidget(head);

  // Tab strip + new tab.
  auto *tabRow = new QWidget(this);
  auto *tabRowLayout = new QHBoxLayout(tabRow);
  tabRowLayout->setContentsMargins(6, 0, 6, 0);
  tabRowLayout->setSpacing(4);
  tabBar_ = new QTabBar(tabRow);
  tabBar_->setDocumentMode(true);
  tabBar_->setExpanding(false);
  tabBar_->setTabsClosable(true);
  tabBar_->setMovable(true);
  tabBar_->setFont(uiFont(11));
  const bool glass = backdrop::active();
  QPalette tabPalette = tabBar_->palette();
  tabPalette.setColor(QPalette::Window, glass ? QColor(Qt::transparent) : theme().bgLayout);
  tabPalette.setColor(QPalette::Base, glass ? QColor(Qt::transparent) : theme().bgSubtle);
  tabPalette.setColor(QPalette::WindowText, theme().textSecondary);
  tabPalette.setColor(QPalette::Text, theme().textSecondary);
  tabPalette.setColor(QPalette::Button, glass ? QColor(Qt::transparent) : theme().bgSubtle);
  tabPalette.setColor(QPalette::ButtonText, theme().textSecondary);
  tabBar_->setPalette(tabPalette);
  connect(tabBar_, &QTabBar::tabCloseRequested, this, &PreviewPanel::closeTab);
  connect(tabBar_, &QTabBar::currentChanged, this, [this](int index) {
    if (!switching_ && index >= 0) selectTab(index);
  });
  tabRowLayout->addWidget(tabBar_, 1);
  auto *newTab = new IconButton(QStringLiteral("plus"), 12, tabRow);
  newTab->setFixedSize(24, 24);
  newTab->setToolTip(QStringLiteral("New preview tab"));
  connect(newTab, &QAbstractButton::clicked, this, [this] { addTab(); });
  tabRowLayout->addWidget(newTab);
  outer->addWidget(tabRow);

  // Address bar.
  auto *bar = new QWidget(this);
  auto *barLayout = new QHBoxLayout(bar);
  barLayout->setContentsMargins(6, 4, 6, 6);
  barLayout->setSpacing(3);
  back_ = new IconButton(QStringLiteral("arrow-left"), 12, bar);
  back_->setFixedSize(24, 24);
  back_->setToolTip(QStringLiteral("Back"));
  connect(back_, &QAbstractButton::clicked, this, &PreviewPanel::goBack);
  barLayout->addWidget(back_);
  forward_ = new IconButton(QStringLiteral("arrow-right"), 12, bar);
  forward_->setFixedSize(24, 24);
  forward_->setToolTip(QStringLiteral("Forward"));
  connect(forward_, &QAbstractButton::clicked, this, &PreviewPanel::goForward);
  barLayout->addWidget(forward_);
  auto *reload = new IconButton(QStringLiteral("refresh"), 12, bar);
  reload->setFixedSize(24, 24);
  reload->setToolTip(QStringLiteral("Reload"));
  connect(reload, &QAbstractButton::clicked, this, [this] {
    if (!tabs_.isEmpty()) renderTarget(tabs_[activeTab_].target);
  });
  barLayout->addWidget(reload);

  url_ = new QLineEdit(bar);
  url_->setFont(codeFont(10.5));
  url_->setPlaceholderText(QStringLiteral("Enter http:// or https:// URL"));
  url_->setFrame(false);
  url_->setClearButtonEnabled(true);
  QPalette urlPalette = url_->palette();
  urlPalette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().bgSubtle);
  urlPalette.setColor(QPalette::Text, theme().textPrimary);
  urlPalette.setColor(QPalette::PlaceholderText, theme().textMuted);
  url_->setPalette(urlPalette);
  url_->setFixedHeight(24);
  connect(url_, &QLineEdit::returnPressed, this, [this] { navigate(url_->text().trimmed()); });
  url_->installEventFilter(this);
  barLayout->addWidget(url_, 1);
  outer->addWidget(bar);

  // Body stack.
  body_ = new QStackedWidget(this);
  emptyView_ = new QLabel(QStringLiteral("Enter a file path or URL above,\nor open a file from the project tree."), body_);
  emptyView_->setAlignment(Qt::AlignCenter);
  emptyView_->setFont(uiFont(11));
  QPalette emptyPalette;
  emptyPalette.setColor(QPalette::WindowText, theme().textMuted);
  emptyView_->setPalette(emptyPalette);
  body_->addWidget(emptyView_);
  textView_ = new QPlainTextEdit(body_);
  textView_->setReadOnly(true);
  textView_->setFrameShape(QFrame::NoFrame);
  textView_->setFont(codeFont(11));
  textView_->setLineWrapMode(QPlainTextEdit::NoWrap);
  textView_->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  QPalette textPalette = textView_->palette();
  textPalette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().bgLayout);
  textPalette.setColor(QPalette::Text, theme().textSecondary);
  textView_->setPalette(textPalette);
  body_->addWidget(textView_);
  markdownView_ = new QTextEdit(body_);
  markdownView_->setReadOnly(true);
  markdownView_->setFrameShape(QFrame::NoFrame);
  markdownView_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  markdownView_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  markdownView_->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  markdownView_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  markdownView_->document()->setDocumentMargin(16);
  QPalette markdownPalette = markdownView_->palette();
  markdownPalette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().bgLayout);
  markdownPalette.setColor(QPalette::Text, theme().textPrimary);
  markdownView_->setPalette(markdownPalette);
  body_->addWidget(markdownView_);
  auto *imageScroll = new QScrollArea(body_);
  imageScroll->setFrameShape(QFrame::NoFrame);
  imageScroll->setWidgetResizable(true);
  imageScroll->setBackgroundRole(QPalette::Base);
  imageScroll->setPalette(textView_->palette());
  imageView_ = new QLabel(imageScroll);
  imageView_->setAlignment(Qt::AlignCenter);
  imageScroll->setWidget(imageView_);
  imageView_->setAutoFillBackground(false);
  if (backdrop::active()) imageScroll->viewport()->setAutoFillBackground(false);
  body_->addWidget(imageScroll);
  externalView_ = new QWidget(body_);
  auto *externalLayout = new QVBoxLayout(externalView_);
  externalLayout->setContentsMargins(18, 18, 18, 18);
  externalLayout->addStretch(1);
  externalLabel_ = new QLabel(externalView_);
  externalLabel_->setWordWrap(true);
  externalLabel_->setAlignment(Qt::AlignCenter);
  externalLabel_->setFont(codeFont(10.5));
  QPalette externalPalette;
  externalPalette.setColor(QPalette::WindowText, theme().textSecondary);
  externalLabel_->setPalette(externalPalette);
  externalLayout->addWidget(externalLabel_);
  auto *openExternal = new PillButton(QStringLiteral("Open in browser"), QStringLiteral("external"), externalView_);
  connect(openExternal, &QAbstractButton::clicked, this, [this] {
    if (tabs_.isEmpty()) return;
    const QString target = tabs_[activeTab_].target;
    if (isUrl(target)) QDesktopServices::openUrl(QUrl(target));
  });
  externalLayout->addWidget(openExternal, 0, Qt::AlignHCenter);
#ifdef LAZYCODER_WEBENGINE
  const QString hintText =
      QStringLiteral("Web pages render here in the embedded browser. Local files are previewed here too.");
#else
  const QString hintText =
      QStringLiteral("The native build does not embed a web engine, so web pages open in your browser. "
                     "Local files are previewed here.");
#endif
  auto *hint = new QLabel(hintText, externalView_);
  hint->setWordWrap(true);
  hint->setAlignment(Qt::AlignCenter);
  hint->setFont(uiFont(10));
  QPalette hintPalette;
  hintPalette.setColor(QPalette::WindowText, theme().textMuted);
  hint->setPalette(hintPalette);
  externalLayout->addWidget(hint);
  externalLayout->addStretch(1);
  body_->addWidget(externalView_);
  previewHost_ = new QWidget(body_);
  previewLayout_ = new QVBoxLayout(previewHost_);
  previewLayout_->setContentsMargins(0, 0, 0, 0);
  previewLayout_->setSpacing(0);
  body_->addWidget(previewHost_);
  outer->addWidget(body_, 1);

  addTab();
  updateNavigation();
}

bool PreviewPanel::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == url_ && event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->key() == Qt::Key_Escape) {
      url_->setText(tabs_.isEmpty() ? QString() : tabs_[activeTab_].target);
      url_->clearFocus();
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

void PreviewPanel::setWorkspace(const QString &root)
{
  workspace_ = root;
}

QString PreviewPanel::resolve(const QString &target) const
{
  if (target.isEmpty()) return {};
  if (QFileInfo(target).isAbsolute()) return target;
  if (workspace_.isEmpty()) return target;
  return workspace_ + QLatin1Char('/') + target;
}

void PreviewPanel::addTab(const QString &target)
{
  // Cap live tabs (each materializes a WebEngine view): evict the oldest
  // non-active tab before minting another.
  if (tabs_.size() >= 12) closeTab(activeTab_ == 0 ? 1 : 0);
  Tab tab;
  tab.target = target;
  tab.title = target.isEmpty() ? QStringLiteral("New tab")
                               : isUrl(target) ? QUrl(target).host() : QFileInfo(target).fileName();
  tabs_.append(tab);
  switching_ = true;
  tabBar_->addTab(tab.title);
  tabBar_->setCurrentIndex(tabs_.size() - 1);
  switching_ = false;
  activeTab_ = tabs_.size() - 1;
  if (target.isEmpty()) showEmpty();
  else {
    navigate(target);
  }
}

void PreviewPanel::destroyTabWeb(Tab &tab)
{
#ifdef LAZYCODER_WEBENGINE
  if (!tab.web) return;
  auto *web = tab.web;
  // Null the slot BEFORE deleting: signals fired during destruction
  // (loadFinished etc.) compare against tab.web and must see "no view",
  // not a dangling pointer they would dereference in updateNavigation().
  tab.web = nullptr;
  web->stop();
  body_->removeWidget(web);
  delete web;
#else
  Q_UNUSED(tab);
#endif
}

void PreviewPanel::resetTab(int index)
{
  Tab &tab = tabs_[index];
  destroyTabWeb(tab);
  tab.target.clear();
  tab.history.clear();
  tab.historyIndex = -1;
  tab.consoleLog.clear();
  tab.title = QStringLiteral("New tab");
  switching_ = true;
  tabBar_->setTabText(index, tab.title);
  switching_ = false;
  if (index == activeTab_) {
    url_->clear();
    showEmpty();
    updateNavigation();
  }
}

void PreviewPanel::closeTab(int index)
{
  if (index < 0 || index >= tabs_.size()) return;
  if (tabs_.size() <= 1) {
    // Keep one tab row, but destroy its web view: previously this early
    // return left the Chromium view/renderer (~150MB) alive forever, so
    // agent tabs supposedly auto-closed at turn end never freed anything
    // when they happened to be the only tab.
    resetTab(index);
    return;
  }
  destroyTabWeb(tabs_[index]);
  tabs_.remove(index);
  switching_ = true;
  tabBar_->removeTab(index);
  switching_ = false;
  activeTab_ = tabs_.isEmpty() ? -1 : qBound(0, tabBar_->currentIndex(), int(tabs_.size()) - 1);
  emit tabClosed(index);
  if (activeTab_ >= 0) renderTarget(tabs_[activeTab_].target);
  updateNavigation();
}

void PreviewPanel::selectTab(int index)
{
  activeTab_ = index;
  renderTarget(tabs_[index].target);
  updateNavigation();
}

void PreviewPanel::setTabTitle(int index, const QString &title)
{
  if (index < 0 || index >= tabs_.size()) return;
  tabs_[index].title = title;
  switching_ = true;
  tabBar_->setTabText(index, QFontMetrics(tabBar_->font()).elidedText(title, Qt::ElideRight, 130));
  switching_ = false;
}

void PreviewPanel::navigate(const QString &target, bool push)
{
  if (target.isEmpty() || tabs_.isEmpty()) return;
  if (push) {
    Tab &tab = tabs_[activeTab_];
    tab.history.remove(tab.historyIndex + 1, tab.history.size() - tab.historyIndex - 1);
    tab.history.append(target);
    tab.historyIndex = tab.history.size() - 1;
    while (tab.history.size() > 50) {
      tab.history.removeFirst();
      tab.historyIndex = qMax(0, tab.historyIndex - 1);
    }
  }
  tabs_[activeTab_].target = target;
  renderTarget(target);
  updateNavigation();
}

void PreviewPanel::goBack()
{
  Tab &tab = tabs_[activeTab_];
#ifdef LAZYCODER_WEBENGINE
  if (tab.web && tab.web->history()->canGoBack()) {
    tab.web->back();
    return;
  }
#endif
  if (tab.historyIndex <= 0) return;
  --tab.historyIndex;
  const QString target = tab.history[tab.historyIndex];
  tabs_[activeTab_].target = target;
  renderTarget(target);
  updateNavigation();
}

void PreviewPanel::goForward()
{
  Tab &tab = tabs_[activeTab_];
#ifdef LAZYCODER_WEBENGINE
  if (tab.web && tab.web->history()->canGoForward()) {
    tab.web->forward();
    return;
  }
#endif
  if (tab.historyIndex + 1 >= tab.history.size()) return;
  ++tab.historyIndex;
  const QString target = tab.history[tab.historyIndex];
  tabs_[activeTab_].target = target;
  renderTarget(target);
  updateNavigation();
}

void PreviewPanel::updateNavigation()
{
  if (tabs_.isEmpty()) {
    back_->setEnabled(false);
    forward_->setEnabled(false);
    return;
  }
  const Tab &tab = tabs_[activeTab_];
#ifdef LAZYCODER_WEBENGINE
  if (tab.web) {
    back_->setEnabled(tab.web->history()->canGoBack() || tab.historyIndex > 0);
    forward_->setEnabled(tab.web->history()->canGoForward()
                          || tab.historyIndex + 1 < tab.history.size());
    return;
  }
#endif
  back_->setEnabled(tab.historyIndex > 0);
  forward_->setEnabled(tab.historyIndex + 1 < tab.history.size());
}

void PreviewPanel::renderTarget(const QString &target)
{
  url_->setText(target);
  if (target.isEmpty()) {
    showEmpty();
    return;
  }
  if (isUrl(target)) {
    setTabTitle(activeTab_, QUrl(target).host());
    showExternal(target);
    return;
  }
  const QString path = resolve(target);
  const QFileInfo info(path);
  if (!info.exists() || !info.isFile()) {
    setTabTitle(activeTab_, target);
    showText(QStringLiteral("Not found: ") + path, false);
    return;
  }
  setTabTitle(activeTab_, info.fileName());
  if (isImage(path)) {
    showImage(path);
    return;
  }
  {
    const FileKind kind = classifyFile(path);
    if (kind == FileKind::Pdf || kind == FileKind::Media) {
#ifdef LAZYCODER_WEBENGINE
      showExternal(QUrl::fromLocalFile(path).toString());
#else
      showPreviewWidget(makeFilePreview(path, previewHost_));
#endif
      return;
    }
    if (kind != FileKind::Text) {
      showPreviewWidget(makeFilePreview(path, previewHost_));
      return;
    }
  }
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    showText(QFile::tr("Cannot read: %1").arg(file.errorString()), false);
    return;
  }
  const QByteArray data = file.read(2 * 1024 * 1024);
  if (data.contains('\0')) {
    showText(QStringLiteral("Binary file (%1 bytes) - no preview").arg(info.size()), false);
    return;
  }
  const QString text = QString::fromUtf8(data);
  if (isMarkdown(path)) showMarkdown(text);
  else if (isHtml(path)) {
    renderHtml(markdownView_->document(), text);
    body_->setCurrentWidget(markdownView_);
  }
  else showText(text, true);
}

void PreviewPanel::showEmpty()
{
  url_->clear();
  body_->setCurrentWidget(emptyView_);
}

void PreviewPanel::showText(const QString &text, bool mono)
{
  textView_->setFont(mono ? codeFont(11) : uiFont(12));
  textView_->setPlainText(text);
  body_->setCurrentWidget(textView_);
}

void PreviewPanel::showMarkdown(const QString &text)
{
  MarkdownRenderer renderer(theme());
  renderer.render(markdownView_->document(), text);
  body_->setCurrentWidget(markdownView_);
}

void PreviewPanel::showPreviewWidget(QWidget *widget)
{
  while (QLayoutItem *item = previewLayout_->takeAt(0)) {
    if (QWidget *w = item->widget())
      w->deleteLater();
    delete item;
  }
  if (widget)
    previewLayout_->addWidget(widget, 1);
  body_->setCurrentWidget(previewHost_);
}

void PreviewPanel::showImage(const QString &path)
{
  // Decode downscaled (was: full-resolution QPixmap for any image size).
  QImageReader reader(path);
  const QSize size = reader.size();
  if (size.isValid() && size.width() > 1600) {
    reader.setScaledSize(size.scaled(1600, 1600, Qt::KeepAspectRatio));
  }
  const QPixmap pixmap = QPixmap::fromImage(reader.read());
  if (pixmap.isNull()) {
    showText(QStringLiteral("Cannot display this image"), false);
    return;
  }
  const int width = qMax(120, body_->width() - 24);
  imageView_->setPixmap(pixmap.width() > width
                           ? pixmap.scaledToWidth(width, Qt::SmoothTransformation)
                           : pixmap);
  body_->setCurrentWidget(imageView_->parentWidget());
}

void PreviewPanel::showExternal(const QString &url)
{
#ifdef LAZYCODER_WEBENGINE
  if (showWeb(url)) return;
#endif
  externalLabel_->setText(url);
  body_->setCurrentWidget(externalView_);
}

#ifdef LAZYCODER_WEBENGINE
namespace {
// In Qt6, QWebEnginePage::javaScriptConsoleMessage is a protected VIRTUAL
// handler, not a signal. The previous code connected to it as if it were a
// signal (via a re-exporting `using`), which failed at runtime with
// "signal not found in LoggingPage" — console capture never worked and
// preview_snapshot always returned an empty console. Override it properly
// and forward to a plain callback the panel installs.
class LoggingPage : public QWebEnginePage {
public:
  using QWebEnginePage::QWebEnginePage;
  std::function<void(QWebEnginePage::JavaScriptConsoleMessageLevel, const QString &, int,
                     const QString &)>
      consoleHandler;

protected:
  void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel level, const QString &message,
                                int lineNumber, const QString &sourceID) override
  {
    if (consoleHandler) consoleHandler(level, message, lineNumber, sourceID);
  }
};

// Locate QtWebEngineProcess for the embedded viewer (system install, the
// .deb bundle layout, or a local SDK via LAZYCODER_WEBENGINE_PROCESS).
void ensureWebEngineProcessPath()
{
  if (qEnvironmentVariableIsSet("QTWEBENGINEPROCESS_PATH")) return;
  const QString appDir = QCoreApplication::applicationDirPath();
  const QStringList candidates{
      qEnvironmentVariable("LAZYCODER_WEBENGINE_PROCESS"),
      appDir + QStringLiteral("/../lib/qt6/libexec/QtWebEngineProcess"),
      appDir + QStringLiteral("/libexec/QtWebEngineProcess"),
      QLibraryInfo::location(QLibraryInfo::BinariesPath) + QStringLiteral("/QtWebEngineProcess"),
      QStringLiteral("/usr/lib/qt6/libexec/QtWebEngineProcess"),
  };
  for (const QString &candidate : candidates) {
    if (!candidate.isEmpty() && QFileInfo::exists(candidate)) {
      qputenv("QTWEBENGINEPROCESS_PATH", QFileInfo(candidate).absoluteFilePath().toUtf8());
      return;
    }
  }
}
} // namespace

bool PreviewPanel::showWeb(const QString &url)
{
  if (tabs_.isEmpty()) return false;
  ensureWebEngineProcessPath();
  Tab &tab = tabs_[activeTab_];
  if (!tab.web) {
    tab.web = new QWebEngineView(body_);
    auto *page = new LoggingPage(tab.web);
    tab.web->setPage(page);
    // Bound the shared profile's HTTP cache instead of letting every tab's
    // browsing grow it without limit for the life of the process.
    static bool cacheCapped = false;
    if (!cacheCapped) {
      cacheCapped = true;
      page->profile()->setHttpCacheMaximumSize(100 * 1024 * 1024);
    }
    body_->addWidget(tab.web);
    QWebEngineView *web = tab.web;
    connect(web, &QWebEngineView::urlChanged, this, [this, web](const QUrl &newUrl) {
      if (switching_ || tabs_.isEmpty()) return;
      Tab &current = tabs_[activeTab_];
      if (current.web != web) return;
      const QString text = newUrl.toString();
      current.target = text;
      url_->setText(text);
      if (current.history.isEmpty() || current.history.last() != text) {
        current.history.remove(current.historyIndex + 1, current.history.size() - current.historyIndex - 1);
        current.history.append(text);
        current.historyIndex = current.history.size() - 1;
        while (current.history.size() > 50) {
          current.history.removeFirst();
          current.historyIndex = qMax(0, current.historyIndex - 1);
        }
      }
      updateNavigation();
    });
    connect(web, &QWebEngineView::titleChanged, this, [this, web](const QString &title) {
      if (!tabs_.isEmpty() && tabs_[activeTab_].web == web && !title.isEmpty())
        setTabTitle(activeTab_, title);
    });
    connect(web, &QWebEngineView::loadFinished, this, [this] { updateNavigation(); });
    page->consoleHandler =
        [this, web](QWebEnginePage::JavaScriptConsoleMessageLevel level, const QString &message,
                    int lineNumber, const QString &sourceId) {
      for (Tab &entry : tabs_) {
        if (entry.web != web) continue;
        const QString tag = level == QWebEnginePage::ErrorMessageLevel ? QStringLiteral("error")
            : level == QWebEnginePage::WarningMessageLevel             ? QStringLiteral("warn")
                                                                       : QStringLiteral("log");
        entry.consoleLog.append(QStringLiteral("[%1] %2 (%3:%4)")
                                     .arg(tag, message,
                                          sourceId.isEmpty() ? QStringLiteral("page") : sourceId)
                                     .arg(lineNumber));
        while (entry.consoleLog.size() > 120) entry.consoleLog.removeFirst();
        break;
      }
    };
  }
  body_->setCurrentWidget(tab.web);
  const QUrl target(url);
  if (tab.web->url() != target) tab.web->load(target);
  updateNavigation();
  return true;
}

QWebEngineView *PreviewPanel::webViewAt(int index) const
{
  if (index < 0 || index >= tabs_.size()) return nullptr;
  return tabs_.at(index).web;
}
#endif

QStringList PreviewPanel::consoleLogAt(int index) const
{
  if (index < 0 || index >= tabs_.size()) return {};
  return tabs_.at(index).consoleLog;
}

void PreviewPanel::openDefaultFile()
{
  if (hasContent() || workspace_.isEmpty()) return;
  for (const QString &name : {QStringLiteral("README.md"), QStringLiteral("index.html"),
                              QStringLiteral("package.json")}) {
    const QString path = workspace_ + QLatin1Char('/') + name;
    if (QFileInfo::exists(path)) {
      navigate(path);
      return;
    }
  }
}

QString PreviewPanel::tabTargetAt(int index) const
{
  return (index >= 0 && index < tabs_.size()) ? tabs_[index].target : QString();
}

QString PreviewPanel::tabTitleAt(int index) const
{
  return (index >= 0 && index < tabs_.size()) ? tabs_[index].title : QString();
}

void PreviewPanel::openNewTab(const QString &target)
{
  addTab(target);
}

void PreviewPanel::selectTabAt(int index)
{
  if (index >= 0 && index < tabs_.size()) {
    if (tabBar_) tabBar_->setCurrentIndex(index);
    selectTab(index);
  }
}

void PreviewPanel::closeTabAt(int index)
{
  if (index >= 0 && index < tabs_.size()) closeTab(index);
}

void PreviewPanel::openFile(const QString &path)
{
  if (!path.isEmpty()) {
    if (tabs_.isEmpty()) addTab();
    navigate(path);
  }
}

void PreviewPanel::openUrl(const QString &url)
{
  if (!url.isEmpty()) {
    if (tabs_.isEmpty()) addTab();
    navigate(url);
  }
}

void PreviewPanel::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  // No fadeIn() here: a QGraphicsOpacityEffect on this panel forces the
  // whole subtree (including QWebEngineView) through offscreen software
  // compositing, which made first paint slow/blank for seconds.
}

void PreviewPanel::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  const Theme &t = theme();
  if (!backdrop::surface(this, painter, QRectF(rect()), 0, backdrop::Level::Panel)) {
    painter.fillRect(rect(), t.bgLayout);
    painter.setPen(QPen(t.borderTertiary, 1));
    painter.drawLine(0, 0, 0, height());
  }
}

} // namespace lazycoder

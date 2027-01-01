#include "platform/providerlimits.h"
#include "platform/usageservice.h"
#include "ui/mainwindow.h"


#include <QRegularExpression>
#include <QThread>

#include <QFutureWatcher>

#include <QtConcurrent/QtConcurrentRun>

#include "platform/processtree.h"
#include "platform/notify.h"

#include <algorithm>

#include "core/backgroundstore.h"
#include "core/memory.h"
#include "ui/backdrop.h"
#include "ui/glass_prompts.h"
#include "ui/glass_surfaces.h"
#include "core/tokens.h"
#include "core/update.h"
#include "platform/updater.h"
#include "agent/appcontrol.h"
#include "agent/mcpmanager.h"
#include "agent/skilldraft.h"
#include "agent/skillinstallmanager.h"
#include "agent/skills.h"
#include "agent/tools.h"
#include "agent/externalagent.h"
#include "agent/goal.h"
#include "agent/swarm.h"
#include "ui/authwindow.h"
#include "ui/markdown.h"

#include "agent/context.h"
#include "core/logger.h"
#include "core/paths.h"
#include "core/usagelimit.h"
#include "ui/bootoverlay.h"
#include "ui/activitysidebar.h"
#include "ui/glisseloader.h"
#include "ui/chatpanels.h"
#include "ui/chatregistry.h"
#include "ui/chatview.h"
#include "ui/chatwindow.h"
#include "ui/splitarea.h"
#include "ui/composer.h"
#include "ui/contextpanel.h"
#include "ui/dockerpanel.h"
#include "ui/glasscontextmenu.h"
#include "ui/glassdialog.h"
#include "ui/glassbutton.h"
#include "ui/glasspaint.h"
#include "ui/homeview.h"
#include "ui/icons.h"
#include "ui/settingsdialog.h"
#include "ui/inboxpanel.h"
#include "service/serviceclient.h"
#include "ui/skilldialog.h"
#include "ui/previewpanel.h"
#include "ui/shimmer.h"
#include "ui/projectswitcher.h"
#include "ui/sidebar.h"
#include "ui/swarmpanel.h"
#include "ui/terminalpanel.h"
#include "ui/threadview.h"
#include "ui/titlebar.h"
#include "ui/usagelimitbar.h"
#include "ui/usageoverlay.h"
#include "ui/notificationcenter.h"
#include "ui/widgets.h"
#include "ide/IdePage.h"
#include "pascal/PascalPage.h"
#include "pascal/PascalPlanGenerator.h"
#include "team/TeamPage.h"
#include "team/TeamProjects.h"
#include "team/TeamRunner.h"
#include "team/TeamRoles.h"

#include <memory>

#include <QAction>
#include <QApplication>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QFrame>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextDocument>
#include <QSplitter>
#include <QClipboard>
#include <QCloseEvent>
#include <QDateTime>
#include <QPointer>
#include <QDirIterator>
#include <QRadioButton>
#include <QButtonGroup>
#include <QPlainTextEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QCryptographicHash>
#include <QProcess>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QTextEdit>
#include <QFile>
#include <QFileDialog>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QSaveFile>
#include <QTextBrowser>
#include <QMenu>
#include <QSystemTrayIcon>
#include <QVariantAnimation>
#include <QPainter>
#include <QBuffer>
#include <QImage>
#include <QPixmap>
#include <QPainterPath>
#include <QPushButton>
#include <QShortcut>
#include <QStackedWidget>
#include <QTimer>
#include <QEventLoop>
#include <QElapsedTimer>
#ifdef LAZYCODER_WEBENGINE
#include <QWebEngineView>
#endif
#include <QScreen>
#include <QStandardPaths>
#include <QToolTip>
#include <QUuid>
#include <QProgressBar>
#include <QVBoxLayout>

#include <functional>
#include <cmath>

namespace lazycoder {

namespace {

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

// Start the background daemon without inheriting our stdio descriptors.
// Inherited pipes keep terminals, test runners and ctest blocked waiting for
// EOF long after the desktop process has exited.
void startDetachedService()
{
  const QString beside = QCoreApplication::applicationDirPath() + QStringLiteral("/lazycoderd");
  const QString program = QFileInfo::exists(beside) ? beside : QStringLiteral("lazycoderd");
  QProcess process;
  process.setProgram(program);
  process.setStandardInputFile(QProcess::nullDevice());
  process.setStandardOutputFile(QProcess::nullDevice());
  process.setStandardErrorFile(QProcess::nullDevice());
  if (!process.startDetached()) logWarn(QStringLiteral("lazycoderd: could not start: ") + process.errorString());
}

// Live token estimation: output chars are text + reasoning + tool arguments.
qint64 liveToolArgumentChars(const QVector<ToolCall> &calls)
{
  qint64 chars = 0;
  for (const ToolCall &call : calls) {
    const QString argumentsText = call.extra.value(QStringLiteral("argumentsText")).toString();
    if (!argumentsText.isEmpty()) {
      chars += argumentsText.size();
    } else if (!call.input.isEmpty()) {
      chars += QJsonDocument(call.input).toJson(QJsonDocument::Compact).size();
    }
  }
  return chars;
}

qint64 liveOutputCharCount(const LiveStream &live)
{
  return live.content.size() + live.reasoning.size()
      + liveToolArgumentChars(live.toolCalls);
}

// Generation-active time excludes tool execution: the clock is closed while
// any tool call is running and reopened when the last one finishes.
qint64 liveGenerationElapsed(const LiveStream &live, qint64 now)
{
  qint64 total = live.generationMs;
  if (live.generationResumedAt > 0 && live.runningToolCount() == 0)
    total += qMax<qint64>(0, now - live.generationResumedAt);
  return total;
}

void markLiveGenerationStarted(LiveStream &live, qint64 now)
{
  if (!live.firstDeltaAt) live.firstDeltaAt = now;
  if (live.generationResumedAt == 0 && live.runningToolCount() == 0)
    live.generationResumedAt = now;
}

void applyLiveToolTransition(LiveStream &live, int before, int after, qint64 now)
{
  if (before == 0 && after > 0 && live.generationResumedAt > 0) {
    live.generationMs += qMax<qint64>(0, now - live.generationResumedAt);
    live.generationResumedAt = 0;
  } else if (before > 0 && after == 0 && live.firstDeltaAt > 0) {
    live.generationResumedAt = now;
  }
}

// Atomic JSON write for the small state files (projects/automations/
// window state/model limits): in-place truncation loses the file on
// crash or disk-full mid-write.
bool writeJsonFile(const QString &path, const QJsonObject &root, bool indented = true)
{
  QSaveFile out(path);
  if (!out.open(QIODevice::WriteOnly)) return false;
  const QByteArray bytes =
      QJsonDocument(root).toJson(indented ? QJsonDocument::Indented : QJsonDocument::Compact);
  return out.write(bytes) == bytes.size() && out.commit();
}

QString titleFrom(const QString &content)
{
  const QString clean = content.simplified();
  return clean.left(60);
}

QString modeLabel(const QString &mode)
{
  return mode == QStringLiteral("ask") ? QStringLiteral("Ask")
         : mode == QStringLiteral("plan") ? QStringLiteral("Plan")
         : mode == QStringLiteral("debug") ? QStringLiteral("Debug")
                                           : QStringLiteral("Code");
}

// The model a task records: the external engine's own model when one is set.
QString sessionModelFor(const AppSettings &settings)
{
  const QString engineModel = settings.agentEngine == QStringLiteral("claude") ? settings.claudeModel
      : settings.agentEngine == QStringLiteral("opencode")                      ? settings.opencodeModel
      : settings.agentEngine == QStringLiteral("antigravity")                   ? settings.antigravityModel
                                                                                : QString();
  const QString raw = engineModel.trimmed().isEmpty() ? settings.model : engineModel.trimmed();
  // deepseek-v4.1-flash free models display under their product names.
  if (raw == QStringLiteral("opencode/muse-ember-1.1-free")
      || raw == QStringLiteral("muse-ember-1.1-free")) return QStringLiteral("Muse Ember 1.1");
  if (raw == QStringLiteral("opencode/subq-savant-1.4-free")
      || raw == QStringLiteral("subq-savant-1.4-free")) return QStringLiteral("SubQ Savant 1.4");
  return raw;
}

// .popover-main card used by the status/context popovers.
// .bg-item: 26px pill, pulsing accent dot, mono label, kind pill, action.
class BgChip : public QWidget {
public:
  BgChip(const QString &label, const QString &kindText, bool killable,
         const QString &actionTip, QWidget *parent = nullptr)
      : QWidget(parent)
  {
    setFixedHeight(26);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);

    const QFont labelFont = codeFont(10.5);
    const QFontMetrics labelMetrics(labelFont);
    label_ = labelMetrics.elidedText(label, Qt::ElideRight, 320);
    labelWidth_ = labelMetrics.horizontalAdvance(label_);
    kind_ = kindText.toUpper();
    QFont kindFont = uiFont(10, QFont::DemiBold);
    kindFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.36);
    kindFont_ = kindFont;
    kindWidth_ = QFontMetrics(kindFont).horizontalAdvance(kind_) + 12;
    setFixedWidth(9 + 6 + 6 + labelWidth_ + 6 + kindWidth_ + 6 + 24 + 4);

    action_ = new IconButton(killable ? QStringLiteral("stop") : QStringLiteral("close"),
                             killable ? 9 : 10, this);
    action_->setFixedSize(24, 24);
    action_->setRadius(12);
    action_->setTone(killable ? Tone::Danger : Tone::Muted);
    action_->setToolTip(actionTip);
    action_->move(width() - 26, 1);
    connect(action_, &QAbstractButton::clicked, this, [this] {
      if (onAction) onAction();
    });

    pulseTimer_ = new QTimer(this);
    pulseTimer_->setInterval(50);
    connect(pulseTimer_, &QTimer::timeout, this, [this] {
      phase_ = (phase_ + 9) % 360; // 2s cycle
      update();
    });
    // Only tick while visible; showEvent() starts it for chips created
    // while their popover/bar is hidden.
    if (uiAnimationsEnabled() && isVisible()) pulseTimer_->start();
  }

  std::function<void()> onOpen;
  std::function<void()> onAction;

protected:
  void showEvent(QShowEvent *event) override
  {
    QWidget::showEvent(event);
    if (uiAnimationsEnabled() && pulseTimer_ && !pulseTimer_->isActive()) pulseTimer_->start();
  }

  void hideEvent(QHideEvent *event) override
  {
    if (pulseTimer_) pulseTimer_->stop();
    QWidget::hideEvent(event);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF chipBounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, painter, chipBounds, 13, backdrop::Level::Popup)) {
      painter.setPen(QPen(t.border, 1));
      painter.setBrush(t.bgContainer);
      painter.drawRoundedRect(chipBounds, 13, 13);
    }

    const qreal phase01 = phase_ / 360.0;
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.alpha(t.accent, 0.45 * (1.0 - phase01)));
    painter.drawEllipse(QPointF(12, 13), 3.0 + 2.5 * phase01, 3.0 + 2.5 * phase01);
    painter.setBrush(t.accent);
    painter.drawEllipse(QPointF(12, 13), 3, 3);

    painter.setFont(codeFont(10.5));
    painter.setPen(t.textPrimary);
    painter.drawText(QRectF(21, 0, labelWidth_, height()), Qt::AlignVCenter | Qt::AlignLeft, label_);
    if (underMouse() && mapFromGlobal(QCursor::pos()).x() < width() - 22) {
      painter.setPen(QPen(t.textPrimary, 1));
      painter.drawLine(QPointF(21, height() - 5.5), QPointF(21 + labelWidth_, height() - 5.5));
    }

    const QRectF kindRect(21 + labelWidth_ + 6, (height() - 15) / 2.0, kindWidth_, 15);
    if (!backdrop::surface(this, painter, kindRect, 7, backdrop::Level::Control)) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.dark ? t.fillSecondary : t.bgMuted);
      painter.drawRoundedRect(kindRect, 7, 7);
    }
    painter.setFont(kindFont_);
    painter.setPen(t.textTertiary);
    painter.drawText(kindRect, Qt::AlignCenter, kind_);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && event->position().x() < width() - 22 && onOpen) {
      onOpen();
      event->accept();
      return;
    }
    QWidget::mousePressEvent(event);
  }

  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
    if (action_) action_->move(width() - 22, 4);
  }

private:
  IconButton *action_ = nullptr;
  QTimer *pulseTimer_ = nullptr;
  QString label_;
  QString kind_;
  QFont kindFont_;
  int labelWidth_ = 0;
  int kindWidth_ = 0;
  int phase_ = 0;
};

class PopupCard : public QWidget {
public:
  explicit PopupCard(QWidget *parent = nullptr)
      : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint)
  {
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_TranslucentBackground);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    // Soft offset shadow approximating --shadow-lg (two stacked layers).
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.alpha(t.shadowLg, 0.55));
    painter.drawRoundedRect(rect().adjusted(1, 4, -1, -2), 12, 12);
    painter.setBrush(t.alpha(t.shadowLg, 0.35));
    painter.drawRoundedRect(rect().adjusted(0, 2, 0, -1), 11, 11);
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, painter, bounds, 10, backdrop::Level::Popup)) {
      painter.setPen(QPen(t.borderTertiary, 1));
      painter.setBrush(t.bgElevated);
      painter.drawRoundedRect(bounds, 10, 10);
    }
  }
};

QWidget *showAnchoredPopupRect(const QRect &anchorRect, bool above, bool alignRight,
                               const std::function<void(QVBoxLayout *)> &build)
{
  auto *card = new PopupCard();
  auto *layout = new QVBoxLayout(card);
  layout->setContentsMargins(4, 5, 4, 5);
  layout->setSpacing(0);
  build(layout);
  card->adjustSize();
  const QPoint global = anchorRect.topLeft();
  const QScreen *screen = QGuiApplication::screenAt(global);
  const QRect available = screen ? screen->availableGeometry() : QRect(global, card->size());
  int x = alignRight ? global.x() + anchorRect.width() - card->width() : global.x();
  x = qBound(available.left(), x, qMax(available.left(), available.right() - card->width()));
  int y = above ? global.y() - card->height() - 6 : global.y() + anchorRect.height() + 6;
  if (y < available.top()) y = global.y() + anchorRect.height() + 6;
  if (y + card->height() > available.bottom()) y = global.y() - card->height() - 6;
  card->move(x, y);
  card->show();
  fadeIn(card, 150); // popover-in
  return card;
}

QWidget *showAnchoredPopup(QWidget *anchor, bool above, bool alignRight,
                           const std::function<void(QVBoxLayout *)> &build)
{
  return showAnchoredPopupRect(
      QRect(anchor->mapToGlobal(anchor->rect().topLeft()), anchor->size()), above, alignRight, build);
}

void closePopupForSender(QObject *senderObj)
{
  for (QObject *o = senderObj; o; o = o->parent()) {
    if (auto *card = dynamic_cast<PopupCard *>(o)) {
      card->close();
      return;
    }
  }
}

// .pm-row: 28px row, icon + left-aligned label, hover wash (Electron
// popover items are flex rows; QPushButton would center the label).
class MenuRowButton : public QAbstractButton {
public:
  MenuRowButton(const QString &iconName, const QString &label, bool muted, QWidget *parent = nullptr)
      : QAbstractButton(parent), icon_(iconName), label_(label), muted_(muted)
  {
    setFixedHeight(28);
    setMinimumWidth(210);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

  void setMuted(bool muted)
  {
    muted_ = muted;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool hover = underMouse() && isEnabled();
    if (hover) {
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgHover);
        painter.drawRoundedRect(rect(), 6, 6);
      }
    }
    const QColor fg = muted_ ? t.textMuted : (hover ? t.textPrimary : t.textSecondary);
    int x = 8;
    if (!icon_.isEmpty()) {
      paintIcon(painter, icon_, QRectF(x, (height() - 13) / 2.0, 13, 13),
                muted_ ? t.textMuted : t.textTertiary);
      x += 13 + 8;
    }
    painter.setFont(uiFont(12));
    painter.setPen(fg);
    const QString shown = QFontMetrics(uiFont(12)).elidedText(label_, Qt::ElideRight,
                                                              qMax(20, width() - x - 8));
    painter.drawText(QRectF(x, 0, width() - x - 8, height()), Qt::AlignVCenter | Qt::AlignLeft, shown);
  }

private:
  QString icon_;
  QString label_;
  bool muted_ = false;
};

// .popover-item row button (icon + label) used by the anchored menus.
MenuRowButton *popupMenuItem(QVBoxLayout *layout, const QString &iconName, const QString &label,
                           const std::function<void()> &run, bool muted = false)
{
  auto *button = new MenuRowButton(iconName, label, muted, layout->parentWidget());
  QObject::connect(button, &QAbstractButton::clicked, button, [button, run] {
    closePopupForSender(button);
    if (run) run();
  });
  layout->addWidget(button);
  return button;
}

// Painted bottom strip (.statusbar): clickable connection / workspace /
// branch / changes items on the left, bell + context meter on the right.
// Painted bottom strip (.statusbar): clickable connection / workspace /
// branch / changes items on the left, notification bell on the right.
class StatusStrip : public QWidget {
public:
  explicit StatusStrip(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(metrics::statusbarHeight);
    setMouseTracking(true);
    repaintOnThemeChange(this);
  }

  bool unread_ = false;
  std::function<void()> onNotifications;
  std::function<void()> onConnection;
  std::function<void()> onWorkspace;
  std::function<void()> onBranch;
  std::function<void()> onChanges;

  void setUnread(bool unread)
  {
    if (unread_ == unread) return;
    unread_ = unread;
    update();
  }

  void setData(const QString &connection, bool connected, const QString &workspace,
               const QString &branch, int changes)
  {
    connection_ = connection;
    connected_ = connected;
    workspace_ = workspace;
    branch_ = branch;
    changes_ = changes;
    update();
  }

protected:
  void mouseMoveEvent(QMouseEvent *event) override
  {
    const QPointF pos = event->position();
    QString hover;
    if (connectionRect_.contains(pos)) hover = QStringLiteral("connection");
    else if (workspaceRect_.contains(pos)) hover = QStringLiteral("workspace");
    else if (branchRect_.contains(pos)) hover = QStringLiteral("branch");
    else if (changesRect_.contains(pos)) hover = QStringLiteral("changes");
    else if (bellRect_.contains(pos)) hover = QStringLiteral("bell");
    if (hover != hover_) {
      hover_ = hover;
      update();
    }
    if (!hover.isEmpty()) setCursor(Qt::PointingHandCursor);
    else setCursor(Qt::ArrowCursor);
    QToolTip::hideText();
    QWidget::mouseMoveEvent(event);
  }

  void leaveEvent(QEvent *event) override
  {
    hover_.clear();
    QToolTip::hideText();
    update();
    QWidget::leaveEvent(event);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    const QPointF pos = event->position();
    const auto fire = [&](const QRectF &rect, const std::function<void()> &callback) {
      if (rect.contains(pos) && callback) {
        callback();
        return true;
      }
      return false;
    };
    if (fire(connectionRect_, onConnection) || fire(workspaceRect_, onWorkspace)
        || fire(branchRect_, onBranch) || fire(changesRect_, onChanges)
        || fire(bellRect_, onNotifications)) {
      return;
    }
    QWidget::mousePressEvent(event);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (!backdrop::surface(this, painter, QRectF(rect()), 0, backdrop::Level::Panel)) {
      painter.fillRect(rect(), t.statusBg);
      painter.setPen(QPen(t.borderTertiary, 1));
      painter.drawLine(0, 0, width(), 0);
    }

    const qreal midY = height() / 2.0;
    const QFont font = uiFont(10);
    const QFontMetrics metrics(font);
    qreal x = 8;

    const auto itemHover = [&](const QRectF &rect, const QString &id) {
      if (hover_ != id) return;
      if (!backdrop::surface(this, painter, rect.adjusted(0.5, 0.5, -0.5, -0.5), 5,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgHover);
        painter.drawRoundedRect(rect, 5, 5);
      }
    };

    // Connection: dot (+ soft ring when ok) + label.
    {
      const qreal w = 12 + metrics.horizontalAdvance(connection_) + 12;
      connectionRect_ = QRectF(x, midY - 9.5, w, 19);
      itemHover(connectionRect_, QStringLiteral("connection"));
      if (connected_) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.successSoft);
        painter.drawEllipse(QPointF(x + 9, midY), 4.5, 4.5);
        painter.setBrush(t.success);
        painter.drawEllipse(QPointF(x + 9, midY), 2.5, 2.5);
      } else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.textMuted);
        painter.drawEllipse(QPointF(x + 9, midY), 2.5, 2.5);
      }
      painter.setFont(font);
      painter.setPen(connected_ ? t.success : t.textTertiary);
      painter.drawText(QPointF(x + 15, midY + 3.5), connection_);
      x += w + 1;
    }

    const auto item = [&](const QString &iconName, const QString &text, const QString &id, QRectF *rectOut) {
      const QString elided = metrics.elidedText(text, Qt::ElideMiddle, 160);
      const qreal w = 6 + 11 + 5 + metrics.horizontalAdvance(elided) + 6;
      *rectOut = QRectF(x, midY - 9.5, w, 19);
      itemHover(*rectOut, id);
      paintIcon(painter, iconName, QRectF(x + 6, midY - 5.5, 11, 11), t.textMuted, 1.4);
      painter.setFont(font);
      painter.setPen(t.textTertiary);
      painter.drawText(QPointF(x + 22, midY + 3.5), elided);
      x += w + 1;
    };
    item(QStringLiteral("folder"), workspace_, QStringLiteral("workspace"), &workspaceRect_);
    item(QStringLiteral("git-branch"), branch_, QStringLiteral("branch"), &branchRect_);
    item(QStringLiteral("diff"),
         QStringLiteral("%1 change%2").arg(changes_).arg(changes_ == 1 ? QString() : QStringLiteral("s")),
         QStringLiteral("changes"), &changesRect_);

    // Right: notification bell only (context usage lives in the composer).
    const qreal bellW = 26;
    const qreal rightX = width() - 8;
    bellRect_ = QRectF(rightX - bellW, midY - 9.5, bellW, 19);
    itemHover(bellRect_, QStringLiteral("bell"));
    paintIcon(painter, QStringLiteral("bell"),
              QRectF(bellRect_.center().x() - 5.5, midY - 5.5, 11, 11), t.textTertiary, 1.4);
    if (unread_) {
      const QPointF dot(bellRect_.right() - 6, bellRect_.top() + 5);
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.statusBg);
      painter.drawEllipse(dot, 4, 4);
      painter.setBrush(t.danger);
      painter.drawEllipse(dot, 2.5, 2.5);
    }
  }

private:
  QString connection_ = QStringLiteral("Local");
  bool connected_ = false;
  QString workspace_;
  QString branch_;
  int changes_ = 0;
  QString hover_;
  QRectF connectionRect_, workspaceRect_, branchRect_, changesRect_, bellRect_;
};

// app.js onUpdateState overlay: available -> downloading -> ready ->
// installing, with forced updates installing themselves on completion.
class UpdateDialog : public QDialog {
public:
  UpdateDialog(Updater *updater, const UpdateManifest &manifest, const UpdateDecision &decision,
               const QString &manifestUrl, const UpdateFile &file, QWidget *parent)
      : QDialog(parent), updater_(updater), manifest_(manifest), decision_(decision),
        manifestUrl_(manifestUrl), file_(file)
  {
    const QString titleText = decision_.forced ? QStringLiteral("Update required")
                                               : QStringLiteral("Update available");
    setWindowTitle(titleText);
    setModal(true);
    setObjectName(QStringLiteral("updateDialog"));
    resize(580, 470);
    QPalette palette = this->palette();
    palette.setColor(QPalette::Window, backdrop::active() ? QColor(Qt::transparent) : theme().bgLayout);
    palette.setColor(QPalette::WindowText, theme().textPrimary);
    setPalette(palette);
    if (backdrop::active()) {
      setAttribute(Qt::WA_TranslucentBackground);
      setAutoFillBackground(false);
    }

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(10);

    auto *head = new QHBoxLayout;
    head->setSpacing(10);
    auto *glyph = new QLabel(this);
    glyph->setPixmap(iconPixmap(QStringLiteral("download"), 16, theme().textSecondary,
                                devicePixelRatioF()));
    head->addWidget(glyph, 0, Qt::AlignTop);
    auto *headCopy = new QWidget(this);
    auto *headCopyLayout = new QVBoxLayout(headCopy);
    headCopyLayout->setContentsMargins(0, 0, 0, 0);
    headCopyLayout->setSpacing(2);
    auto *title = new QLabel(titleText, headCopy);
    title->setFont(uiFont(17, QFont::DemiBold));
    headCopyLayout->addWidget(title);
    auto *sub = new QLabel(QStringLiteral("LazyCode %1 → %2")
                               .arg(QStringLiteral(LAZYCODER_VERSION), manifest_.version),
                           headCopy);
    sub->setFont(uiFont(11));
    QPalette subPalette;
    subPalette.setColor(QPalette::WindowText, theme().textTertiary);
    sub->setPalette(subPalette);
    headCopyLayout->addWidget(sub);
    head->addWidget(headCopy, 1);
    const bool critical = decision_.severity == QStringLiteral("critical");
    auto *severity = new QLabel(critical ? QStringLiteral("Critical") : QStringLiteral("Normal"), this);
    severity->setFont(uiFont(10, QFont::DemiBold));
    severity->setAutoFillBackground(true);
    {
      QPalette severityPalette = severity->palette();
      const QColor tone = critical ? theme().danger : theme().textTertiary;
      severityPalette.setColor(QPalette::Window, theme().alpha(tone, 0.14));
      severityPalette.setColor(QPalette::WindowText, tone);
      severity->setPalette(severityPalette);
    }
    severity->setContentsMargins(8, 3, 8, 3);
    head->addWidget(severity, 0, Qt::AlignTop);
    layout->addLayout(head);

    notes_ = new QTextEdit(this);
    notes_->setReadOnly(true);
    notes_->setFrameShape(QFrame::NoFrame);
    notes_->document()->setDocumentMargin(8);
    QPalette notesPalette = notes_->palette();
    notesPalette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().bgSubtle);
    notesPalette.setColor(QPalette::Text, theme().textPrimary);
    notes_->setPalette(notesPalette);
    MarkdownRenderer renderer(theme());
    renderer.render(notes_->document(), manifest_.notes.isEmpty()
        ? QStringLiteral("No release notes were published for this update.")
        : manifest_.notes);
    layout->addWidget(notes_, 1);

    progress_ = new QProgressBar(this);
    progress_->setRange(0, 100);
    progress_->setValue(0);
    progress_->hide();
    layout->addWidget(progress_);
    status_ = new QLabel(this);
    status_->setFont(uiFont(11));
    status_->setPalette(subPalette);
    layout->addWidget(status_);

    hint_ = new QLabel(this);
    hint_->setFont(uiFont(11));
    hint_->setPalette(subPalette);
    hint_->setWordWrap(true);
    layout->addWidget(hint_);

    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    later_ = new GlassButton(QStringLiteral("Later"), this);
    later_->setVisible(!decision_.forced);
    connect(later_, &QAbstractButton::clicked, this, [this] {
      if (decision_.forced) return;
      updater_->postpone();
      updater_->abort();
      reject();
    });
    buttons->addWidget(later_);
    update_ = new GlassButton(QStringLiteral("Update now"), this);
    update_->setPrimary(true);
    connect(update_, &QAbstractButton::clicked, this, [this] {
      if (state_ == State::Ready) beginInstall();
      else if (state_ == State::Available || state_ == State::Error) beginDownload();
    });
    buttons->addWidget(update_);
    layout->addLayout(buttons);
    update_->setFocus();

    connect(updater_, &Updater::progress, this, [this](qint64 received, qint64 total) {
      const int percent = total > 0 ? int(received * 100 / total) : 0;
      progress_->setValue(percent);
      status_->setText(QStringLiteral("Downloading the installer… %1%").arg(percent));
    });
    connect(updater_, &Updater::downloadFailed, this, [this](const QString &message) {
      state_ = State::Error;
      progress_->hide();
      status_->setText(message);
      updateHint(message);
      update_->setText(QStringLiteral("Update now"));
      update_->setEnabled(file_.usable());
      later_->setEnabled(true);
    });
    connect(updater_, &Updater::downloaded, this, [this](const QString &path) {
      downloadedPath_ = path;
      state_ = State::Ready;
      progress_->setValue(100);
      progress_->show();
      status_->setText(QStringLiteral("The installer is downloaded and verified."));
      updateHint(QString());
      if (decision_.forced) {
        beginInstall();
      } else {
        update_->setText(QStringLiteral("Restart and install"));
        update_->setEnabled(true);
        later_->setEnabled(true);
      }
    });
    connect(updater_, &Updater::installOpened, this, [this](const QString &) {
      state_ = State::Ready;
      status_->setText(QStringLiteral("The installer was opened with your desktop's installer. "
                                      "Finish there, then relaunch LazyCode."));
      update_->setText(QStringLiteral("Installer opened"));
      update_->setEnabled(false);
      later_->setEnabled(true);
    });
    connect(updater_, &Updater::installFailed, this, [this](const QString &message) {
      state_ = State::Ready;
      status_->setText(QStringLiteral("The installer is downloaded and verified."));
      updateHint(message);
      update_->setText(QStringLiteral("Restart and install"));
      update_->setEnabled(true);
    });
    connect(updater_, &Updater::installed, this, [this] {
      installed_ = true;
      // Electron installUpdate: app.relaunch() + exit(0) after the install.
      // An AppImage was replaced on disk while running from its mount, so
      // relaunch the image file itself, not the stale mounted executable.
      const QStringList args = QCoreApplication::arguments().mid(1);
      QString relaunch = QCoreApplication::applicationFilePath();
      const QString appImage = qEnvironmentVariable("APPIMAGE");
      if (!appImage.isEmpty() && QFileInfo::exists(appImage)) relaunch = appImage;
      QProcess::startDetached(relaunch, args);
      QCoreApplication::quit();
    });

    if (!file_.usable()) {
      state_ = State::Error;
      updateHint(QStringLiteral("No installer is published for this platform yet."));
      update_->setEnabled(false);
    } else {
      updateHint(QString());
    }
  }

  // Electron check(): forced or non-postponed updates download immediately.
  void beginDownload()
  {
    if (!file_.usable() || state_ == State::Downloading || state_ == State::Installing) return;
    state_ = State::Downloading;
    progress_->show();
    progress_->setValue(0);
    status_->setText(QStringLiteral("Downloading the installer… 0%"));
    update_->setText(QStringLiteral("Downloading…"));
    update_->setEnabled(false);
    later_->setEnabled(false);
    const QString directory = paths::updatesDir();
    QDir().mkpath(directory);
    QString base = file_.raw.value(QStringLiteral("fileName")).toString();
    if (base.isEmpty()) {
      const QString source = file_.parts.isEmpty() ? file_.url : file_.parts.first();
      base = QFileInfo(QUrl(source).path()).fileName().replace(
          QRegularExpression(QStringLiteral("\\.part\\d+$")), QString());
    }
    if (base.isEmpty()) base = QStringLiteral("lazycoder-update.deb");
    updater_->download(file_, manifestUrl_, directory + QLatin1Char('/') + base);
  }

protected:
  void paintEvent(QPaintEvent *event) override
  {
    if (!backdrop::active()) {
      QDialog::paintEvent(event);
      return;
    }
    QPainter painter(this);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10,
                      backdrop::Level::Popup);
  }

  void closeEvent(QCloseEvent *event) override
  {
    // Forced updates cannot be dismissed (the overlay hides Later).
    if (decision_.forced && !installed_) {
      event->ignore();
      return;
    }
    QDialog::closeEvent(event);
  }

private:
  enum class State { Available, Downloading, Ready, Installing, Error };

  void beginInstall()
  {
    state_ = State::Installing;
    status_->setText(QStringLiteral("Installing the update…"));
    update_->setText(QStringLiteral("Installing…"));
    update_->setEnabled(false);
    later_->setEnabled(false);
    updater_->install(downloadedPath_);
  }

  void updateHint(const QString &error)
  {
    const bool critical = decision_.severity == QStringLiteral("critical");
    QString text;
    if (decision_.forced) {
      text = critical
          ? QStringLiteral("This is a critical update. It downloads and installs automatically - "
                           "the app restarts when it is done.")
          : QStringLiteral("This update is required before you can keep using the app. "
                           "It installs automatically.");
    } else {
      text = QStringLiteral("You can keep working and update later.");
    }
    if (!error.isEmpty()) text += QLatin1Char(' ') + error;
    hint_->setText(text);
  }

  Updater *updater_ = nullptr;
  UpdateManifest manifest_;
  UpdateDecision decision_;
  QString manifestUrl_;
  UpdateFile file_;
  QString downloadedPath_;
  State state_ = State::Available;
  bool installed_ = false;
  QTextEdit *notes_ = nullptr;
  QProgressBar *progress_ = nullptr;
  QLabel *status_ = nullptr;
  QLabel *hint_ = nullptr;
  GlassButton *later_ = nullptr;
  GlassButton *update_ = nullptr;
};

QString qssColor(const QColor &color)
{
  if (color.alpha() == 255) return color.name(QColor::HexRgb);
  return QStringLiteral("rgba(%1,%2,%3,%4)")
      .arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
}

class AutomationGlyphTile : public QWidget {
public:
  explicit AutomationGlyphTile(const QString &icon, QWidget *parent = nullptr)
      : QWidget(parent), icon_(icon)
  {
    setFixedSize(38, 38);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor bg = t.violet;
    bg.setAlphaF(t.dark ? 0.15 : 0.11);
    QColor border = t.violet;
    border.setAlphaF(t.dark ? 0.30 : 0.24);
    p.setPen(QPen(border, 1));
    p.setBrush(bg);
    p.drawRoundedRect(r, 10, 10);
    paintIcon(p, icon_, QRectF(10, 10, 18, 18), t.violet, 1.8);
  }

private:
  QString icon_;
};

class AutomationSelect : public QAbstractButton {
public:
  explicit AutomationSelect(QWidget *parent = nullptr) : QAbstractButton(parent)
  {
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setFixedHeight(38);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
  }

  void addItem(const QString &label, const QString &value)
  {
    items_.append({label, value});
    if (current_ < 0) current_ = 0;
    updateAccessibleText();
    update();
  }

  int findData(const QString &value) const
  {
    for (int i = 0; i < items_.size(); ++i) {
      if (items_.at(i).second == value) return i;
    }
    return -1;
  }

  void setCurrentIndex(int index)
  {
    if (index < 0 || index >= items_.size() || index == current_) return;
    current_ = index;
    updateAccessibleText();
    update();
  }

  int currentIndex() const { return current_; }

  QString currentData() const
  {
    return current_ >= 0 && current_ < items_.size() ? items_.at(current_).second : QString();
  }

  QString currentText() const
  {
    return current_ >= 0 && current_ < items_.size() ? items_.at(current_).first : QString();
  }

  QSize sizeHint() const override { return QSize(200, 38); }
  QSize minimumSizeHint() const override { return QSize(120, 38); }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const bool hot = underMouse() || hasFocus() || popupOpen_;
    if (!backdrop::surface(this, p, r, 8, backdrop::Level::Control)) {
      p.setPen(QPen(popupOpen_ || hasFocus() ? t.violetFocus
                         : hot                    ? t.borderStrong
                                                  : t.border,
                     1));
      p.setBrush(t.bgSubtle);
      p.drawRoundedRect(r, 8, 8);
    }
    p.setFont(uiFont(12));
    p.setPen(t.textPrimary);
    const QRectF textRect(12, 0, width() - 42, height());
    p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
               QFontMetricsF(uiFont(12)).elidedText(currentText(), Qt::ElideRight, textRect.width()));
    paintIcon(p, QStringLiteral("chevron-down"),
              QRectF(width() - 26, (height() - 14) / 2.0, 14, 14), t.textTertiary, 1.6);
    if (keyboardFocus_ && hasFocus()) paintHIGFocusRing(p, r, 8);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton) {
      openMenu();
      return;
    }
    QAbstractButton::mousePressEvent(event);
  }

  void keyPressEvent(QKeyEvent *event) override
  {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter
        || event->key() == Qt::Key_Space || event->key() == Qt::Key_Down
        || event->key() == Qt::Key_Alt) {
      openMenu();
      return;
    }
    QAbstractButton::keyPressEvent(event);
  }

  void enterEvent(QEnterEvent *event) override
  {
    QAbstractButton::enterEvent(event);
    update();
  }
  void leaveEvent(QEvent *event) override
  {
    QAbstractButton::leaveEvent(event);
    update();
  }
  void focusInEvent(QFocusEvent *event) override
  {
    QAbstractButton::focusInEvent(event);
    keyboardFocus_ = isKeyboardFocusReason(event->reason());
    update();
  }
  void focusOutEvent(QFocusEvent *event) override
  {
    QAbstractButton::focusOutEvent(event);
    keyboardFocus_ = false;
    update();
  }

private:
  void updateAccessibleText()
  {
    const QString text = currentText();
    if (!text.isEmpty()) setAccessibleDescription(text);
  }

  void openMenu()
  {
    if (items_.isEmpty() || popupOpen_) return;
    QVector<GlassMenuItem> menuItems;
    for (int i = 0; i < items_.size(); ++i) {
      GlassMenuItem item;
      item.label = items_.at(i).first;
      item.onSelect = [this, i] {
        current_ = i;
        updateAccessibleText();
        update();
      };
      menuItems.append(item);
    }
    auto *menu = new ContextMenu(this);
    menu->setItems(menuItems);
    menu->setMenuLabel(accessibleName().isEmpty() ? QStringLiteral("Choose option")
                                                  : accessibleName());
    connect(menu, &ContextMenu::openChanged, this, [this, menu](bool open) {
      if (!open) {
        popupOpen_ = false;
        update();
        menu->deleteLater();
      }
    });
    popupOpen_ = true;
    update();
    menu->openAt(mapToGlobal(QPoint(0, height() + 6)));
  }

  QVector<QPair<QString, QString>> items_;
  int current_ = -1;
  bool popupOpen_ = false;
  bool keyboardFocus_ = false;
};

class AutomationToggleCard : public QWidget {
public:
  explicit AutomationToggleCard(QWidget *parent = nullptr) : QWidget(parent)
  {
    setAttribute(Qt::WA_TranslucentBackground);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, p, r, 10, backdrop::Level::Control)) {
      p.setPen(QPen(t.borderTertiary, 1));
      p.setBrush(t.bgSubtle);
      p.drawRoundedRect(r, 10, 10);
    }
  }
};

class AutomationEditor : public QWidget {
public:
  AutomationEditor(const QJsonObject &item, QWidget *parent) : QWidget(parent), item_(item)
  {
    setObjectName(QStringLiteral("automationEditor"));
    setGeometry(parent->rect());
    setAttribute(Qt::WA_DeleteOnClose);
    setFocusPolicy(Qt::StrongFocus);
    repaintOnThemeChange(this);

    const Theme &t = theme();
    card_ = new QWidget(this);
    card_->setObjectName(QStringLiteral("automationEditorCard"));
    card_->setAutoFillBackground(false);
    auto *layout = new QVBoxLayout(card_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    const bool editing = !item_.value(QStringLiteral("id")).toString().isEmpty();

    auto *head = new QWidget(card_);
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(22, 18, 16, 14);
    headLayout->setSpacing(12);
    headLayout->addWidget(new AutomationGlyphTile(QStringLiteral("sparkles"), head), 0,
                          Qt::AlignVCenter);
    auto *headCopy = new QWidget(head);
    auto *headCopyLayout = new QVBoxLayout(headCopy);
    headCopyLayout->setContentsMargins(0, 0, 0, 0);
    headCopyLayout->setSpacing(2);
    auto *title = new QLabel(editing ? QStringLiteral("Edit automation")
                                     : QStringLiteral("New automation"), headCopy);
    title->setFont(uiFont(16, QFont::DemiBold));
    QPalette titlePalette;
    titlePalette.setColor(QPalette::WindowText, t.textPrimary);
    title->setPalette(titlePalette);
    headCopyLayout->addWidget(title);
    auto *subtitle = new QLabel(QStringLiteral("Reuse a prompt as a repeatable task."), headCopy);
    subtitle->setFont(uiFont(11.5));
    QPalette subPalette;
    subPalette.setColor(QPalette::WindowText, t.textTertiary);
    subtitle->setPalette(subPalette);
    headCopyLayout->addWidget(subtitle);
    headLayout->addWidget(headCopy, 1);
    auto *close = new IconButton(QStringLiteral("close"), 14, head);
    close->setObjectName(QStringLiteral("automationEditorClose"));
    close->setFixedSize(30, 30);
    close->setRadius(8);
    close->setToolTip(QStringLiteral("Close (Esc)"));
    close->setAccessibleName(QStringLiteral("Close automation editor"));
    connect(close, &QAbstractButton::clicked, this, &QWidget::close);
    headLayout->addWidget(close, 0, Qt::AlignTop);
    layout->addWidget(head);

    auto *headDivider = new QWidget(card_);
    headDivider->setFixedHeight(1);
    headDivider->setStyleSheet(QStringLiteral("background:%1;").arg(qssColor(t.borderTertiary)));
    layout->addWidget(headDivider);

    auto *scroll = new QScrollArea(card_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical, scroll));
    scroll->viewport()->setAutoFillBackground(false);
    scroll->setStyleSheet(QStringLiteral("QScrollArea{background:transparent;border:0;}"));

    auto *form = new QWidget(scroll);
    form->setAutoFillBackground(false);
    auto *formLayout = new QVBoxLayout(form);
    formLayout->setContentsMargins(22, 16, 22, 16);
    formLayout->setSpacing(12);

    const QColor fieldBg = t.bgSubtle;
    const QString fieldStyle = QStringLiteral(
        "QLineEdit,QTextEdit{background:%1;border:1px solid %2;border-radius:8px;"
        "padding:7px 10px;color:%3;selection-background-color:%4;selection-color:%5;}"
        "QLineEdit:focus,QTextEdit:focus{border:1px solid %6;}"
        "QLineEdit{min-height:22px;}"
        "QTextEdit{padding:6px 8px;}"
        "QScrollBar:vertical{width:8px;background:transparent;margin:2px;}"
        "QScrollBar::handle:vertical{background:%7;border-radius:4px;min-height:24px;}"
        "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}")
        .arg(qssColor(fieldBg), qssColor(t.border), qssColor(t.textPrimary),
             qssColor(t.selection), qssColor(t.selectionFg), qssColor(t.violetFocus),
             qssColor(t.scrollbar));
    form->setStyleSheet(fieldStyle);

    const auto fieldLabel = [&](const QString &text, QWidget *parent) {
      auto *label = new QLabel(text, parent);
      label->setFont(uiFont(11.5, QFont::DemiBold));
      QPalette palette;
      palette.setColor(QPalette::WindowText, t.textSecondary);
      label->setPalette(palette);
      return label;
    };
    const auto hintLabel = [&](const QString &text, QWidget *parent) {
      auto *label = new QLabel(text, parent);
      label->setFont(uiFont(10.5));
      QPalette palette;
      palette.setColor(QPalette::WindowText, t.textMuted);
      label->setPalette(palette);
      return label;
    };
    const auto styleInput = [&](QWidget *widget) {
      widget->setFont(uiFont(12));
      QPalette palette = widget->palette();
      palette.setColor(QPalette::PlaceholderText, t.textMuted);
      palette.setColor(QPalette::Text, t.textPrimary);
      palette.setColor(QPalette::Base, fieldBg);
      widget->setPalette(palette);
    };
    const auto group = [&](const QString &labelText, QWidget *field, const QString &hint = QString()) {
      auto *container = new QWidget(form);
      auto *box = new QVBoxLayout(container);
      box->setContentsMargins(0, 0, 0, 0);
      box->setSpacing(6);
      box->addWidget(fieldLabel(labelText, container));
      box->addWidget(field);
      if (!hint.isEmpty()) box->addWidget(hintLabel(hint, container));
      return container;
    };

    name_ = new QLineEdit(item_.value(QStringLiteral("name")).toString(), form);
    name_->setMaxLength(80);
    name_->setPlaceholderText(QStringLiteral("Morning project review"));
    name_->setAccessibleName(QStringLiteral("Automation name"));
    styleInput(name_);
    formLayout->addWidget(group(QStringLiteral("Name"), name_));

    prompt_ = new QTextEdit(form);
    prompt_->setPlainText(item_.value(QStringLiteral("prompt")).toString());
    prompt_->setPlaceholderText(QStringLiteral("Review open changes and summarise what needs attention."));
    prompt_->setFixedHeight(110);
    prompt_->setAccessibleName(QStringLiteral("Automation prompt"));
    prompt_->document()->setDocumentMargin(0);
    styleInput(prompt_);
    formLayout->addWidget(group(QStringLiteral("Prompt"), prompt_,
                                QStringLiteral("Runs in a new task with your current project and model.")));

    auto *scheduleRow = new QWidget(form);
    auto *scheduleRowLayout = new QHBoxLayout(scheduleRow);
    scheduleRowLayout->setContentsMargins(0, 0, 0, 0);
    scheduleRowLayout->setSpacing(12);
    schedule_ = new AutomationSelect(form);
    schedule_->setObjectName(QStringLiteral("automationScheduleSelect"));
    schedule_->setAccessibleName(QStringLiteral("When"));
    schedule_->addItem(QStringLiteral("On demand"), QStringLiteral("manual"));
    schedule_->addItem(QStringLiteral("Every hour"), QStringLiteral("hourly"));
    schedule_->addItem(QStringLiteral("Every day"), QStringLiteral("daily"));
    schedule_->addItem(QStringLiteral("Every week"), QStringLiteral("weekly"));
    const int scheduleIndex = schedule_->findData(
        item_.value(QStringLiteral("schedule")).toString(QStringLiteral("manual")));
    schedule_->setCurrentIndex(scheduleIndex < 0 ? 0 : scheduleIndex);
    scheduleRowLayout->addWidget(group(QStringLiteral("When"), schedule_), 1);

    deliver_ = new AutomationSelect(form);
    deliver_->setObjectName(QStringLiteral("automationDeliverSelect"));
    deliver_->setAccessibleName(QStringLiteral("Send result to"));
    deliver_->addItem(QStringLiteral("Inbox"), QStringLiteral("inbox"));
    deliver_->addItem(QStringLiteral("Telegram"), QStringLiteral("telegram"));
    deliver_->addItem(QStringLiteral("Slack"), QStringLiteral("slack"));
    deliver_->addItem(QStringLiteral("Discord"), QStringLiteral("discord"));
    deliver_->addItem(QStringLiteral("Arattai"), QStringLiteral("arattai"));
    const int deliverIndex = deliver_->findData(
        item_.value(QStringLiteral("deliver")).toString(QStringLiteral("inbox")));
    deliver_->setCurrentIndex(deliverIndex < 0 ? 0 : deliverIndex);
    scheduleRowLayout->addWidget(group(QStringLiteral("Send result to"), deliver_), 1);
    formLayout->addWidget(scheduleRow);

    project_ = new QLineEdit(item_.value(QStringLiteral("project")).toString(), form);
    project_->setPlaceholderText(QStringLiteral("Project folder path"));
    project_->setAccessibleName(QStringLiteral("Project"));
    styleInput(project_);
    formLayout->addWidget(group(QStringLiteral("Project"), project_));

    auto *detailsRow = new QWidget(form);
    auto *detailsLayout = new QHBoxLayout(detailsRow);
    detailsLayout->setContentsMargins(0, 0, 0, 0);
    detailsLayout->setSpacing(12);
    check_ = new QLineEdit(item_.value(QStringLiteral("check_command")).toString(), form);
    check_->setPlaceholderText(QStringLiteral("e.g. ctest --output-on-failure"));
    check_->setAccessibleName(QStringLiteral("Check command"));
    styleInput(check_);
    detailsLayout->addWidget(group(QStringLiteral("Check command"), check_), 2);
    timeLimit_ = new QLineEdit(QString::number(item_.value(QStringLiteral("time_limit_sec")).toInt()), form);
    timeLimit_->setPlaceholderText(QStringLiteral("0 = no limit"));
    timeLimit_->setAccessibleName(QStringLiteral("Time limit (seconds)"));
    timeLimit_->setMaximumWidth(150);
    styleInput(timeLimit_);
    detailsLayout->addWidget(group(QStringLiteral("Time limit (seconds)"), timeLimit_), 1);
    formLayout->addWidget(detailsRow);

    auto *enabledRow = new AutomationToggleCard(form);
    auto *enabledLayout = new QHBoxLayout(enabledRow);
    enabledLayout->setContentsMargins(12, 10, 12, 10);
    enabledLayout->setSpacing(10);
    auto *enabledCopy = new QWidget(enabledRow);
    auto *enabledCopyLayout = new QVBoxLayout(enabledCopy);
    enabledCopyLayout->setContentsMargins(0, 0, 0, 0);
    enabledCopyLayout->setSpacing(2);
    auto *enabledTitle = new QLabel(QStringLiteral("Enabled"), enabledCopy);
    enabledTitle->setFont(uiFont(12, QFont::DemiBold));
    QPalette enabledTitlePalette;
    enabledTitlePalette.setColor(QPalette::WindowText, t.textPrimary);
    enabledTitle->setPalette(enabledTitlePalette);
    auto *enabledHint = new QLabel(QStringLiteral("Allow this automation to run"), enabledCopy);
    enabledHint->setFont(uiFont(10.5));
    QPalette enabledHintPalette;
    enabledHintPalette.setColor(QPalette::WindowText, t.textMuted);
    enabledHint->setPalette(enabledHintPalette);
    enabledCopyLayout->addWidget(enabledTitle);
    enabledCopyLayout->addWidget(enabledHint);
    enabled_ = new ToggleSwitch(enabledRow);
    enabled_->setObjectName(QStringLiteral("automationEnabled"));
    enabled_->setAccessibleName(QStringLiteral("Enabled"));
    enabled_->setChecked(item_.value(QStringLiteral("enabled")).toBool(true));
    enabledLayout->addWidget(enabledCopy, 1);
    enabledLayout->addWidget(enabled_, 0, Qt::AlignVCenter);
    formLayout->addWidget(enabledRow);
    formLayout->addStretch(1);

    scroll->setWidget(form);
    layout->addWidget(scroll, 1);

    auto *footDivider = new QWidget(card_);
    footDivider->setFixedHeight(1);
    footDivider->setStyleSheet(QStringLiteral("background:%1;").arg(qssColor(t.borderTertiary)));
    layout->addWidget(footDivider);

    auto *foot = new QWidget(card_);
    auto *footer = new QHBoxLayout(foot);
    footer->setContentsMargins(22, 14, 22, 16);
    footer->setSpacing(8);
    if (editing) {
      auto *remove = new GlassButton(QStringLiteral("Delete"), foot);
      remove->setDestructive(true);
      connect(remove, &QAbstractButton::clicked, this, [this] { if (onDelete) onDelete(); });
      footer->addWidget(remove);
    }
    footer->addStretch(1);
    auto *cancel = new GlassButton(QStringLiteral("Cancel"), foot);
    connect(cancel, &QAbstractButton::clicked, this, &QWidget::close);
    footer->addWidget(cancel);
    auto *saveRun = new GlassButton(QStringLiteral("Save & run"), foot);
    connect(saveRun, &QAbstractButton::clicked, this, [this] { submit(true); });
    footer->addWidget(saveRun);
    auto *save = new GlassButton(QStringLiteral("Save"), foot);
    save->setPrimary(true);
    connect(save, &QAbstractButton::clicked, this, [this] { submit(false); });
    footer->addWidget(save);
    layout->addWidget(foot);

    name_->setFocus();
  }

  std::function<void(const QJsonObject &record, bool run)> onSave;
  std::function<void()> onDelete;

protected:
  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
    if (card_) card_->setGeometry(cardRect().toRect());
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(rect(), QColor(0, 0, 0, 112));
    if (!backdrop::surface(this, painter, cardRect(), 16, backdrop::Level::Panel)) {
      painter.setPen(QPen(theme().border, 1));
      painter.setBrush(theme().bgLayout);
      painter.drawRoundedRect(cardRect(), 16, 16);
    }
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (!cardRect().contains(event->position())) {
      close();
      return;
    }
    QWidget::mousePressEvent(event);
  }

  void keyPressEvent(QKeyEvent *event) override
  {
    if (event->key() == Qt::Key_Escape) {
      close();
      return;
    }
    QWidget::keyPressEvent(event);
  }

private:
  QRectF cardRect() const
  {
    const qreal width = qMin<qreal>(560, this->width() - 40);
    const qreal height = qMin<qreal>(720, this->height() - 40);
    return QRectF((this->width() - width) / 2.0, (this->height() - height) / 2.0, width, height);
  }

  void submit(bool run)
  {
    QJsonObject record = item_;
    record[QStringLiteral("name")] = name_->text().trimmed().isEmpty()
        ? QStringLiteral("Untitled automation") : name_->text().trimmed();
    record[QStringLiteral("prompt")] = prompt_->toPlainText();
    record[QStringLiteral("schedule")] = schedule_->currentData();
    record[QStringLiteral("enabled")] = enabled_->isChecked();
    record[QStringLiteral("project")] = project_->text().trimmed();
    record[QStringLiteral("check_command")] = check_->text().trimmed();
    record[QStringLiteral("time_limit_sec")] = timeLimit_->text().trimmed().toInt();
    record[QStringLiteral("deliver")] = deliver_->currentData();
    if (prompt_->toPlainText().trimmed().isEmpty()) {
      prompt_->setFocus();
      return;
    }
    if (onSave) onSave(record, run);
  }

  QJsonObject item_;
  QWidget *card_ = nullptr;
  QLineEdit *name_ = nullptr;
  QTextEdit *prompt_ = nullptr;
  AutomationSelect *schedule_ = nullptr;
  QLineEdit *project_ = nullptr;
  QLineEdit *check_ = nullptr;
  QLineEdit *timeLimit_ = nullptr;
  AutomationSelect *deliver_ = nullptr;
  ToggleSwitch *enabled_ = nullptr;
};

// app.js openShortcuts: the 11-row shortcut sheet in the shared modal shell.
class ShortcutsDialog : public QWidget {
public:
  explicit ShortcutsDialog(QWidget *parent) : QWidget(parent)
  {
    setGeometry(parent->rect());
    setAttribute(Qt::WA_DeleteOnClose);
    setFocusPolicy(Qt::StrongFocus);
    repaintOnThemeChange(this);

    card_ = new QWidget(this);
    auto *layout = new QVBoxLayout(card_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *head = new QWidget(card_);
    auto *headLayout = new QVBoxLayout(head);
    headLayout->setContentsMargins(18, 16, 16, 13);
    headLayout->setSpacing(3);
    auto *title = new QLabel(QStringLiteral("Keyboard shortcuts"), head);
    title->setFont(uiFont(14, QFont::DemiBold));
    QPalette titlePalette;
    titlePalette.setColor(QPalette::WindowText, theme().textPrimary);
    title->setPalette(titlePalette);
    auto *subtitle = new QLabel(QStringLiteral("Every command is also available in the palette (Ctrl K)."), head);
    subtitle->setFont(uiFont(11));
    QPalette subPalette;
    subPalette.setColor(QPalette::WindowText, theme().textTertiary);
    subtitle->setPalette(subPalette);
    headLayout->addWidget(title);
    headLayout->addWidget(subtitle);
    layout->addWidget(head);

    auto *body = new QWidget(card_);
    auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(18, 17, 18, 17);
    bodyLayout->setSpacing(0);
    const QVector<QPair<QString, QString>> rows = {
        {QStringLiteral("New task"), QStringLiteral("Ctrl N")},
        {QStringLiteral("Open project folder"), QStringLiteral("Ctrl O")},
        {QStringLiteral("Command palette"), QStringLiteral("Ctrl K")},
        {QStringLiteral("Go to file"), QStringLiteral("Ctrl P")},
        {QStringLiteral("Toggle sidebar"), QStringLiteral("Ctrl B")},
        {QStringLiteral("Toggle terminal"), QStringLiteral("Ctrl `")},
        {QStringLiteral("Save active file"), QStringLiteral("Ctrl S")},
        {QStringLiteral("Open settings"), QStringLiteral("Ctrl ,")},
        {QStringLiteral("Send message"), QStringLiteral("Enter")},
        {QStringLiteral("New line in composer"), QStringLiteral("Shift Enter")},
        {QStringLiteral("Close popover / dialog"), QStringLiteral("Esc")},
    };
    for (const auto &row : rows) {
      auto *rowWidget = new QWidget(body);
      auto *rowLayout = new QHBoxLayout(rowWidget);
      rowLayout->setContentsMargins(2, 7, 2, 7);
      auto *label = new QLabel(row.first, rowWidget);
      label->setFont(uiFont(12));
      QPalette labelPalette;
      labelPalette.setColor(QPalette::WindowText, theme().textSecondary);
      label->setPalette(labelPalette);
      auto *keys = new KbdChip(row.second, rowWidget);
      rowLayout->addWidget(label, 1);
      rowLayout->addWidget(keys);
      bodyLayout->addWidget(rowWidget);
    }
    layout->addWidget(body);

    auto *foot = new QWidget(card_);
    auto *footLayout = new QHBoxLayout(foot);
    footLayout->setContentsMargins(16, 12, 16, 14);
    footLayout->addStretch(1);
    auto *close = new GlassButton(QStringLiteral("Close"), foot);
    close->setPrimary(true);
    connect(close, &QAbstractButton::clicked, this, &QWidget::close);
    footLayout->addWidget(close);
    layout->addWidget(foot);
    setFocus();
  }

protected:
  void resizeEvent(QResizeEvent *event) override
  {
    QWidget::resizeEvent(event);
    if (card_) card_->setGeometry(cardRect().toRect());
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(rect(), QColor(16, 19, 17, 102)); // #10131166
    if (!backdrop::surface(this, painter, cardRect(), 14, backdrop::Level::Popup)) {
      painter.setPen(QPen(theme().borderTertiary, 1));
      painter.setBrush(theme().bgElevated);
      painter.drawRoundedRect(cardRect(), 14, 14);
    }
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (!cardRect().contains(event->position())) close();
    else QWidget::mousePressEvent(event);
  }

  void keyPressEvent(QKeyEvent *event) override
  {
    if (event->key() == Qt::Key_Escape) close();
    else QWidget::keyPressEvent(event);
  }

private:
  class KbdChip : public QLabel {
  public:
    KbdChip(const QString &text, QWidget *parent) : QLabel(text, parent)
    {
      setFont(uiFont(10));
      QPalette palette;
      palette.setColor(QPalette::WindowText, theme().textPrimary);
      setPalette(palette);
      const int w = QFontMetrics(font()).horizontalAdvance(text) + 10;
      setFixedSize(w, 18);
      setAlignment(Qt::AlignCenter);
    }
  protected:
    void paintEvent(QPaintEvent *) override
    {
      QPainter painter(this);
      painter.setRenderHint(QPainter::Antialiasing, true);
      const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
      if (!backdrop::surface(this, painter, bounds, 5, backdrop::Level::Control)) {
        painter.setPen(QPen(theme().borderTertiary, 1));
        painter.setBrush(theme().bgSubtle);
        painter.drawRoundedRect(bounds, 5, 5);
      }
      painter.setFont(font());
      painter.setPen(theme().textPrimary);
      painter.drawText(rect(), Qt::AlignCenter, text());
    }
  };

  QRectF cardRect() const
  {
    const qreal width = qMin<qreal>(560, this->width() - 32);
    const qreal height = qMin<qreal>(520, this->height() - 32);
    return QRectF((this->width() - width) / 2.0, (this->height() - height) / 2.0, width, height);
  }

  QWidget *card_ = nullptr;
};

class CommandPalette : public QWidget {
public:
  struct Command {
    QString icon;
    QString label;
    QString group;
    QString hint;
    QString shortcut;
    QString keywords;
    std::function<void()> run;
  };
  using Provider = std::function<QVector<Command>(const QString &)>;

  CommandPalette(QVector<Command> commands, Provider provider, QWidget *parent)
      : QWidget(parent), commands_(std::move(commands)), provider_(std::move(provider))
  {
    setGeometry(parent->rect());
    setAttribute(Qt::WA_DeleteOnClose);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    input_ = new QLineEdit(this);
    input_->setFrame(false);
    input_->setFont(uiFont(13));
    input_->setPlaceholderText(QStringLiteral("Search commands, tasks, or files…"));
    QPalette palette = input_->palette();
    palette.setColor(QPalette::Base, Qt::transparent);
    palette.setColor(QPalette::Text, theme().textPrimary);
    palette.setColor(QPalette::PlaceholderText, theme().textMuted);
    palette.setColor(QPalette::Highlight, theme().selection);
    input_->setPalette(palette);
    input_->installEventFilter(this);
    connect(input_, &QLineEdit::textChanged, this, [this] {
      filter();
      layoutCard();
      update();
    });
    connect(input_, &QLineEdit::returnPressed, this, [this] { activate(); });
    filter();
    layoutCard();
    show();
    raise();
    fadeIn(this, 190); // palette-in
    input_->setFocus();
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (watched == input_ && event->type() == QEvent::KeyPress) {
      auto *key = static_cast<QKeyEvent *>(event);
      if (key->key() == Qt::Key_Escape) { close(); return true; }
      if (key->key() == Qt::Key_Down) {
        selected_ = qMin(selected_ + 1, int(items_.size()) - 1);
        followSelection_ = true;
        update();
        return true;
      }
      if (key->key() == Qt::Key_Up) {
        selected_ = qMax(0, selected_ - 1);
        followSelection_ = true;
        update();
        return true;
      }
    }
    if (watched == input_ && event->type() == QEvent::Wheel) {
      auto *wheel = static_cast<QWheelEvent *>(event);
      const int delta = wheel->angleDelta().y() != 0 ? wheel->angleDelta().y()
                                                     : wheel->pixelDelta().y();
      followSelection_ = false; // free scroll: don't snap back to the selection
      scrollOffset_ -= delta / 2;
      update();
      return true;
    }
    return QWidget::eventFilter(watched, event);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.fillRect(rect(), QColor(16, 19, 17, 89)); // #10131159

    const QRectF card = cardRect();
    if (!backdrop::surface(this, painter, card, 13, backdrop::Level::Popup)) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.alpha(t.shadowLg, 0.5));
      painter.drawRoundedRect(card.translated(0, 6).adjusted(-2, -2, 2, 2), 15, 15);
      painter.setBrush(t.alpha(t.shadowLg, 0.3));
      painter.drawRoundedRect(card.translated(0, 3).adjusted(-1, -1, 1, 1), 14, 14);
      painter.setPen(QPen(t.border, 1));
      painter.setBrush(t.bgElevated);
      painter.drawRoundedRect(card, 13, 13);
    }

    // Input row (44px): search glyph, divider, Esc chip.
    paintIcon(painter, QStringLiteral("search"), QRectF(card.left() + 12, card.top() + 15, 14, 14),
              t.textTertiary);
    if (!backdrop::active()) {
      painter.setPen(QPen(t.borderTertiary, 1));
      painter.drawLine(QPointF(card.left(), card.top() + 44), QPointF(card.right(), card.top() + 44));
    }
    drawKbd(painter, QRectF(card.right() - 40, card.top() + 13, 28, 18), QStringLiteral("Esc"));

    const qreal resultsTop = card.top() + 44;
    const qreal resultsH = card.height() - 44 - 28;
    const QRectF clip(card.left() + 1, resultsTop, card.width() - 2, resultsH);
    painter.save();
    painter.setClipRect(clip);

    struct Entry { bool header; int item; QString group; qreal y; qreal h; };
    QVector<Entry> entries;
    qreal contentH = 0;
    QString section;
    for (int i = 0; i < items_.size(); ++i) {
      const Command &command = items_[i];
      if (!command.group.isEmpty() && command.group != section) {
        section = command.group;
        entries.append({true, -1, command.group, contentH, 21});
        contentH += 21;
      }
      const qreal rowH = command.hint.isEmpty() ? 38 : 40;
      entries.append({false, i, QString(), contentH, rowH});
      contentH += rowH;
    }
    const qreal innerH = qMax<qreal>(0, resultsH - 10);
    const qreal maxOffset = qMax<qreal>(0, contentH - innerH);
    // Keep the selected row visible (palette.js scrollIntoView nearest),
    // except while the user is free-scrolling with the wheel.
    if (followSelection_) {
      for (const Entry &entry : entries) {
        if (entry.header || entry.item != selected_) continue;
        if (entry.y < scrollOffset_) scrollOffset_ = entry.y;
        else if (entry.y + entry.h > scrollOffset_ + innerH) scrollOffset_ = entry.y + entry.h - innerH;
      }
    }
    scrollOffset_ = qBound<qreal>(0, scrollOffset_, maxOffset);

    rowRects_.clear();
    rowIndices_.clear();
    const QString query = input_ ? input_->text().trimmed() : QString();
    const QString firstWord = query.toLower().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts).value(0);
    for (const Entry &entry : entries) {
      const qreal y = resultsTop + 5 + entry.y - scrollOffset_;
      if (entry.header) {
        QFont groupFont = uiFont(10, QFont::DemiBold);
        groupFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.6);
        painter.setFont(groupFont);
        painter.setPen(t.textTertiary);
        painter.drawText(QRectF(card.left() + 13, y + 5, card.width() - 26, 13),
                         Qt::AlignLeft | Qt::AlignVCenter, entry.group.toUpper());
        continue;
      }
      const Command &command = items_[entry.item];
      const QRectF row(card.left() + 6, y, card.width() - 12, entry.h);
      if (y + entry.h < resultsTop || y > resultsTop + resultsH) continue;
      const bool active = entry.item == selected_;
      if (active) {
        if (!backdrop::surface(this, painter, row, 7, backdrop::Level::Control)) {
          painter.setPen(Qt::NoPen);
          painter.setBrush(t.primarySofter);
          painter.drawRoundedRect(row, 7, 7);
        }
      }
      // Icon tile: 24px, radius 6, bg-subtle.
      const QRectF tile(row.left() + 7, row.center().y() - 12, 24, 24);
      if (!backdrop::surface(this, painter, tile, 6, backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgSubtle);
        painter.drawRoundedRect(tile, 6, 6);
      }
      paintIcon(painter, command.icon.isEmpty() ? QStringLiteral("command") : command.icon,
                QRectF(tile.center().x() - 7, tile.center().y() - 7, 14, 14),
                active ? t.primary : t.textTertiary);
      const qreal labelX = tile.right() + 8;
      qreal rightEdge = row.right() - 8;
      if (!command.shortcut.isEmpty()) {
        const qreal chipW = QFontMetrics(uiFont(10)).horizontalAdvance(command.shortcut) + 12;
        rightEdge = row.right() - 8 - chipW - 8;
        drawKbd(painter, QRectF(row.right() - 8 - chipW, row.center().y() - 9, chipW, 18),
                command.shortcut);
      }
      const qreal copyH = command.hint.isEmpty() ? 15 : 29;
      const qreal labelY = row.top() + (entry.h - copyH) / 2.0;
      const QFont labelFont = uiFont(12);
      const QFontMetrics fm(labelFont);
      const QString elided = fm.elidedText(command.label, Qt::ElideRight, int(rightEdge - labelX));
      painter.setFont(labelFont);
      const int matchAt = firstWord.isEmpty() ? -1 : elided.toLower().indexOf(firstWord);
      if (matchAt < 0) {
        painter.setPen(active ? t.textPrimary : t.textSecondary);
        painter.drawText(QRectF(labelX, labelY, rightEdge - labelX, 15),
                         Qt::AlignLeft | Qt::AlignVCenter, elided);
      } else {
        const int matchLen = firstWord.size();
        const QString before = elided.left(matchAt);
        const QString hit = elided.mid(matchAt, matchLen);
        const QString after = elided.mid(matchAt + matchLen);
        qreal x = labelX;
        painter.setPen(active ? t.textPrimary : t.textSecondary);
        if (!before.isEmpty()) {
          painter.drawText(QPointF(x, labelY + 12), before);
          x += fm.horizontalAdvance(before);
        }
        painter.setFont(uiFont(12, QFont::DemiBold));
        painter.drawText(QPointF(x, labelY + 12), hit);
        x += QFontMetrics(uiFont(12, QFont::DemiBold)).horizontalAdvance(hit);
        painter.setFont(labelFont);
        if (!after.isEmpty()) painter.drawText(QPointF(x, labelY + 12), after);
      }
      if (!command.hint.isEmpty()) {
        painter.setFont(uiFont(10));
        painter.setPen(t.textTertiary);
        painter.drawText(QRectF(labelX, labelY + 15, rightEdge - labelX, 13),
                         Qt::AlignLeft | Qt::AlignTop,
                         QFontMetrics(uiFont(10)).elidedText(command.hint, Qt::ElideRight,
                                                             int(rightEdge - labelX)));
      }
      rowRects_.append(row);
      rowIndices_.append(entry.item);
    }
    painter.restore();

    // Slim scrollbar thumb when the list overflows the card.
    if (maxOffset > 0 && contentH > 0) {
      const qreal thumbH = qMax<qreal>(24, innerH * innerH / contentH);
      const qreal thumbY = resultsTop + 5
          + (scrollOffset_ / maxOffset) * qMax<qreal>(0, innerH - thumbH);
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.scrollbar);
      painter.drawRoundedRect(QRectF(card.right() - 9, thumbY, 4, thumbH), 2, 2);
    }

    if (items_.isEmpty()) {
      painter.setFont(uiFont(11));
      painter.setPen(t.textTertiary);
      const QString text = QStringLiteral("No matching commands")
          + (query.isEmpty() ? QString() : QStringLiteral(" for \u201c%1\u201d").arg(query));
      painter.drawText(QRectF(card.left(), resultsTop, card.width(), resultsH),
                       Qt::AlignCenter, text);
    }

    // Footer.
    const QRectF footer(card.left(), card.bottom() - 28, card.width(), 28);
    if (backdrop::active()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor(255, 255, 255, 14));
      painter.drawRect(footer);
    } else {
      painter.setPen(QPen(t.borderTertiary, 1));
      painter.setBrush(t.bgSubtle);
      painter.drawRect(footer);
      painter.setPen(QPen(t.borderTertiary, 1));
      painter.drawLine(footer.topLeft(), footer.topRight());
    }
    painter.setFont(uiFont(10));
    painter.setPen(t.textMuted);
    drawKbd(painter, QRectF(card.left() + 10, footer.top() + 6, 15, 15), QStringLiteral("↑"));
    drawKbd(painter, QRectF(card.left() + 27, footer.top() + 6, 15, 15), QStringLiteral("↓"));
    painter.drawText(QRectF(card.left() + 46, footer.top(), 120, 28), Qt::AlignLeft | Qt::AlignVCenter,
                     QStringLiteral("navigate"));
    drawKbd(painter, QRectF(card.right() - 70, footer.top() + 6, 15, 15), QStringLiteral("↵"));
    painter.drawText(QRectF(card.right() - 51, footer.top(), 44, 28), Qt::AlignLeft | Qt::AlignVCenter,
                     QStringLiteral("select"));
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    const QRectF card = cardRect();
    if (!card.contains(event->position())) { close(); return; }
    for (int i = 0; i < rowRects_.size(); ++i) {
      if (rowRects_[i].contains(event->position())) {
        selected_ = rowIndices_[i];
        activate();
        return;
      }
    }
    QWidget::mousePressEvent(event);
  }

  void mouseMoveEvent(QMouseEvent *event) override
  {
    bool hit = false;
    for (int i = 0; i < rowRects_.size(); ++i) {
      if (rowRects_[i].contains(event->position())) {
        hit = true;
        if (selected_ != rowIndices_[i]) {
          selected_ = rowIndices_[i];
          followSelection_ = true;
          update();
        }
        break;
      }
    }
    if (hit != pointerCursor_) {
      pointerCursor_ = hit;
      setCursor(hit ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }
    QWidget::mouseMoveEvent(event);
  }

  void wheelEvent(QWheelEvent *event) override
  {
    const int delta = event->angleDelta().y() != 0 ? event->angleDelta().y()
                                                   : event->pixelDelta().y();
    if (delta != 0) {
      followSelection_ = false;
      scrollOffset_ -= delta / 2;
      update();
      event->accept();
    } else {
      QWidget::wheelEvent(event);
    }
  }

private:
  static void drawKbd(QPainter &painter, const QRectF &rect, const QString &text)
  {
    if (backdrop::active()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor(255, 255, 255, 18));
    } else {
      painter.setPen(QPen(theme().borderTertiary, 1));
      painter.setBrush(theme().bgSubtle);
    }
    painter.drawRoundedRect(rect, 5, 5);
    painter.setFont(uiFont(10));
    painter.setPen(theme().textTertiary);
    painter.drawText(rect, Qt::AlignCenter, text);
  }

  qreal contentHeight() const
  {
    qreal h = 0;
    QString section;
    for (const Command &command : items_) {
      if (!command.group.isEmpty() && command.group != section) {
        section = command.group;
        h += 21;
      }
      h += command.hint.isEmpty() ? 38 : 40;
    }
    return h;
  }

  QRectF cardRect() const
  {
    const qreal width = qMin<qreal>(590, this->width() - 32);
    const qreal needed = 44 + 10 + contentHeight() + 28;
    const qreal height = qMin(needed, qMin<qreal>(560, this->height() * 0.7));
    return QRectF((this->width() - width) / 2.0, this->height() * 0.12, width,
                  qMax<qreal>(height, 44 + 28 + 38));
  }

  void layoutCard()
  {
    if (!input_) return;
    const QRectF card = cardRect();
    input_->setGeometry(int(card.left() + 34), int(card.top() + 4), int(card.width() - 86), 36);
  }

  void filter()
  {
    items_.clear();
    const QString queryText = input_ ? input_->text().trimmed() : QString();
    const QStringList words = queryText.toLower().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    const auto matches = [&words](const Command &command) {
      if (words.isEmpty()) return true;
      const QString haystack = (command.label + QLatin1Char(' ') + command.keywords + QLatin1Char(' ')
                                + command.hint).toLower();
      for (const QString &word : words) {
        if (!haystack.contains(word)) return false;
      }
      return true;
    };
    for (const Command &command : commands_) {
      if (matches(command)) items_.append(command);
    }
    if (provider_) {
      for (const Command &extra : provider_(queryText)) {
        const bool duplicate = std::any_of(items_.begin(), items_.end(), [&extra](const Command &c) {
          return c.label == extra.label && c.group == extra.group;
        });
        if (!duplicate) items_.append(extra);
      }
    }
    selected_ = qBound(0, selected_, qMax(0, int(items_.size()) - 1));
    scrollOffset_ = 0;
    followSelection_ = true;
  }

  void activate()
  {
    if (items_.isEmpty()) return;
    const std::function<void()> run = items_[qBound(0, selected_, int(items_.size()) - 1)].run;
    close();
    if (run) run();
  }

  QLineEdit *input_ = nullptr;
  QVector<Command> commands_;
  Provider provider_;
  QVector<Command> items_;
  QVector<QRectF> rowRects_;
  QVector<int> rowIndices_;
  int selected_ = 0;
  qreal scrollOffset_ = 0;
  bool followSelection_ = true; // wheel-scrolling clears this (free scroll)
  bool pointerCursor_ = false;
};

// app.js openQuickOpen: "Go to file" modal with a workspace file search.
class QuickOpenDialog : public QDialog {
public:
  explicit QuickOpenDialog(const QString &root, QWidget *parent) : QDialog(parent), root_(root)
  {
    setWindowTitle(QStringLiteral("Go to file"));
    setModal(true);
    setFixedSize(560, 470);
    QPalette palette = this->palette();
    palette.setColor(QPalette::Window, backdrop::active() ? QColor(Qt::transparent) : theme().bgElevated);
    palette.setColor(QPalette::WindowText, theme().textPrimary);
    setPalette(palette);
    if (backdrop::active()) {
      setAttribute(Qt::WA_TranslucentBackground);
      setAutoFillBackground(false);
    }

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(8);
    auto *title = new QLabel(QStringLiteral("Go to file"), this);
    title->setFont(uiFont(14, QFont::DemiBold));
    layout->addWidget(title);
    auto *subtitle = new QLabel(QStringLiteral("Type a path or filename in %1")
                                    .arg(QFileInfo(root).fileName()), this);
    subtitle->setFont(uiFont(10));
    QPalette subtitlePalette;
    subtitlePalette.setColor(QPalette::WindowText, theme().textTertiary);
    subtitle->setPalette(subtitlePalette);
    layout->addWidget(subtitle);

    input_ = new QLineEdit(this);
    input_->setPlaceholderText(QStringLiteral("Search files…"));
    input_->setFont(uiFont(12));
    input_->setFixedHeight(32);
    applySearchFieldStyle(input_);
    layout->addWidget(input_);

    list_ = new QListWidget(this);
    list_->setFrameShape(QFrame::NoFrame);
    list_->setFont(uiFont(11));
    list_->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
    QPalette listPalette = list_->palette();
    listPalette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().bgElevated);
    listPalette.setColor(QPalette::Text, theme().textSecondary);
    listPalette.setColor(QPalette::Highlight, theme().primarySofter);
    listPalette.setColor(QPalette::HighlightedText, theme().textPrimary);
    list_->setPalette(listPalette);
    layout->addWidget(list_, 1);

    QDirIterator iterator(root, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (iterator.hasNext() && files_.size() < 5000) {
      const QString relative = QDir(root).relativeFilePath(iterator.next());
      if (relative.startsWith(QStringLiteral(".git/")) || relative.contains(QStringLiteral("/.git/"))
          || relative.startsWith(QStringLiteral("build/")) || relative.contains(QStringLiteral("/build/"))
          || relative.startsWith(QStringLiteral("node_modules/"))
          || relative.contains(QStringLiteral("/node_modules/"))
          || relative.startsWith(QStringLiteral(".cache/"))) {
        continue;
      }
      files_ << relative;
    }
    files_.sort();
    filter(QString());

    connect(input_, &QLineEdit::textChanged, this, [this](const QString &text) { filter(text); });
    connect(input_, &QLineEdit::returnPressed, this, [this] {
      if (list_->count() == 0) return;
      list_->setCurrentRow(0);
      accept();
    });
    connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem *) { accept(); });
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem *) { accept(); });
    input_->setFocus();
  }

  QString chosen() const
  {
    return list_->currentItem() ? list_->currentItem()->data(Qt::UserRole).toString() : QString();
  }

protected:
  void paintEvent(QPaintEvent *event) override
  {
    if (!backdrop::active()) {
      QDialog::paintEvent(event);
      return;
    }
    QPainter painter(this);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10,
                      backdrop::Level::Popup);
  }

private:
  void filter(const QString &query)
  {
    list_->clear();
    int shown = 0;
    for (const QString &file : files_) {
      if (!query.isEmpty() && !file.contains(query, Qt::CaseInsensitive)) continue;
      auto *item = new QListWidgetItem(file, list_);
      item->setData(Qt::UserRole, file);
      item->setIcon(QIcon(iconPixmap(QStringLiteral("file"), 12, theme().textTertiary)));
      item->setSizeHint(QSize(0, 26));
      if (++shown >= 40) break;
    }
    if (list_->count() > 0) list_->setCurrentRow(0);
  }

  QString root_;
  QStringList files_;
  QLineEdit *input_ = nullptr;
  QListWidget *list_ = nullptr;
};

// Drag handle between the main column and a side panel (context/Docker,
// preview): 6px hit strip, faint center line at rest, accent while
// hovered/dragging. Deltas stream via onDrag; onRelease persists width.
class PanelResizeHandle : public QWidget {
public:
  explicit PanelResizeHandle(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedWidth(6);
    setCursor(Qt::SizeHorCursor);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

  std::function<void(int)> onDrag;
  std::function<void()> onRelease;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool hot = underMouse() || dragging_;
    painter.setPen(Qt::NoPen);
    painter.setBrush(hot ? t.alpha(t.accent, 0.85) : t.alpha(t.borderStrong, 0.35));
    painter.drawRoundedRect(QRectF(width() / 2.0 - (hot ? 1.5 : 0.75), 8, hot ? 3 : 1.5, height() - 16), 2, 2);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->button() != Qt::LeftButton) return QWidget::mousePressEvent(event);
    dragging_ = true;
    lastX_ = int(event->globalPosition().x());
    grabMouse();
    update();
  }

  void mouseMoveEvent(QMouseEvent *event) override
  {
    if (!dragging_) return QWidget::mouseMoveEvent(event);
    const int gx = int(event->globalPosition().x());
    const int dx = gx - lastX_;
    lastX_ = gx;
    if (dx != 0 && onDrag) onDrag(dx);
  }

  void mouseReleaseEvent(QMouseEvent *event) override
  {
    if (!dragging_) return QWidget::mouseReleaseEvent(event);
    dragging_ = false;
    releaseMouse();
    update();
    if (onRelease) onRelease();
  }

  void enterEvent(QEnterEvent *) override { update(); }
  void leaveEvent(QEvent *) override { update(); }

private:
  bool dragging_ = false;
  int lastX_ = 0;
};

} // namespace

// Aggregated finished-message totals for updateComposerStats. The live
// assistant stub is excluded and handled separately, so the 250 ms tick only
// incrementally extends this cache when a finished message appears.
struct MainWindow::ComposerTotalsCache {
  bool valid = false;
  QString sessionId;
  int finishedCount = 0;
  QString firstId;
  QString lastCoveredId;
  qint64 lastUpdatedAt = 0;
  QJsonObject sessionUsage;
  qint64 sessionTokens = 0;
  bool hasSessionCost = false;
  double sessionCost = 0;
  bool hasInputCost = false;
  double inputCost = 0;
  bool hasOutputCost = false;
  double outputCost = 0;
  QVector<ComposerModelUsage> models;
  qint64 decodeMsTotal = 0;
  qint64 decodeTokens = 0;
  bool hasLastAssistant = false;
  QJsonObject lastUsage;
  QJsonObject lastTiming;
  bool lastCostKnown = false;
  double lastCost = 0;
  int baseContextEstimate = 0;
  int baseContextLimit = -1;
};

namespace {

void addComposerModelAgg(QVector<ComposerModelUsage> &models, const QString &name, qint64 in,
                         qint64 out, bool hasCost, double cost, bool estimated)
{
  if (name.isEmpty()) return;
  for (ComposerModelUsage &agg : models) {
    if (agg.name != name) continue;
    agg.input += in;
    agg.output += out;
    if (hasCost) {
      agg.hasCost = true;
      agg.cost += cost;
    }
    agg.estimated = agg.estimated || estimated;
    return;
  }
  models.append(ComposerModelUsage{name, in, out, hasCost ? cost : 0.0, hasCost, estimated});
}

void resetComposerTotals(MainWindow::ComposerTotalsCache &cache)
{
  cache.sessionUsage = QJsonObject{{QStringLiteral("inputTokens"), 0.0},
                                   {QStringLiteral("cacheReadTokens"), 0.0},
                                   {QStringLiteral("cacheWriteTokens"), 0.0},
                                   {QStringLiteral("outputTokens"), 0.0},
                                   {QStringLiteral("reasoningTokens"), 0.0},
                                   {QStringLiteral("totalTokens"), 0.0}};
  cache.sessionTokens = 0;
  cache.hasSessionCost = false;
  cache.sessionCost = 0;
  cache.hasInputCost = false;
  cache.inputCost = 0;
  cache.hasOutputCost = false;
  cache.outputCost = 0;
  cache.models.clear();
  cache.decodeMsTotal = 0;
  cache.decodeTokens = 0;
  cache.hasLastAssistant = false;
  cache.lastUsage = QJsonObject();
  cache.lastTiming = QJsonObject();
  cache.lastCostKnown = false;
  cache.lastCost = 0;
  cache.baseContextEstimate = 0;
  cache.baseContextLimit = -1;
}

void accumulateComposerMessage(MainWindow::ComposerTotalsCache &cache, const Message &message,
                               const AppSettings &settings)
{
  cache.sessionTokens += qint64(message.usage.value(QStringLiteral("totalTokens")).toDouble());
  for (const char *key : {"inputTokens", "cacheReadTokens", "cacheWriteTokens", "outputTokens",
                          "reasoningTokens", "totalTokens"}) {
    cache.sessionUsage[QLatin1String(key)] =
        cache.sessionUsage.value(QLatin1String(key)).toDouble()
        + message.usage.value(QLatin1String(key)).toDouble();
  }
  const QString modelName = message.extra.value(QStringLiteral("model")).toString().trimmed();
  const CostBreakdown cost = computeUsageCost(message.usage, settings.modelPricing, modelName);
  if (cost.known) {
    cache.hasSessionCost = true;
    cache.sessionCost += cost.total;
  }
  if (cost.hasInputCost) {
    cache.hasInputCost = true;
    cache.inputCost += cost.inputCost;
  }
  if (cost.hasOutputCost) {
    cache.hasOutputCost = true;
    cache.outputCost += cost.outputCost;
  }
  if (message.isAssistant()) {
    const qint64 in = qint64(message.usage.value(QStringLiteral("inputTokens")).toDouble());
    const qint64 out = qint64(message.usage.value(QStringLiteral("outputTokens")).toDouble());
    if (in > 0 || out > 0 || cost.known) {
      QString name = modelName;
      if (name.isEmpty()) name = QStringLiteral("Earlier messages");
      addComposerModelAgg(cache.models, name, in, out, cost.known, cost.total, false);
    }
    if (!message.usage.isEmpty()) {
      cache.hasLastAssistant = true;
      cache.lastUsage = message.usage;
      cache.lastTiming = message.extra.value(QStringLiteral("timing")).toObject();
      cache.lastCostKnown = cost.known;
      cache.lastCost = cost.known ? cost.total : 0.0;
    }
  }
  const QJsonObject timing = message.extra.value(QStringLiteral("timing")).toObject();
  const qint64 decode = qint64(timing.value(QStringLiteral("decodeMs")).toDouble());
  const qint64 output = qint64(message.usage.value(QStringLiteral("outputTokens")).toDouble());
  if (decode > 0 && output > 0) {
    cache.decodeMsTotal += decode;
    cache.decodeTokens += output;
  }
}

} // namespace

MainWindow::~MainWindow()
{
  for (QPointer<QProcess> &process : detectedProcesses_) {
    if (!process) continue;
    if (process->state() != QProcess::NotRunning) {
      process->kill();
      process->waitForFinished(500);
    }
    delete process.data();
  }
  detectedProcesses_.clear();
  // ServiceClient emits connectedChanged(false) from its destructor; during
  // window teardown the title bar/status widgets may already be gone, so cut
  // the signal before child destruction walks the service client.
  if (serviceClient_) QObject::disconnect(serviceClient_, nullptr, this, nullptr);
  // Let any in-flight usage provider scans finish before deleting the
  // service they captured (raw pointer in the QtConcurrent lambdas).
  for (QFutureWatcher<UsageProviderResult> *watcher : usageProviderWatchers_) {
    if (watcher) watcher->waitForFinished();
  }
  usageProviderWatchers_.clear();
  // Subscription-limit fetches capture no MainWindow state (only copied
  // strings); their watchers are children and disconnect on destruction, so
  // closing the app never waits for a slow quota endpoint.
  limitWatchers_.clear();
  delete usageService_;
  usageService_ = nullptr;
  // Destroy the central widget tree before member destructors run. Composers
  // own ModelPickers that detach from catalog_ (a MainWindow member) in their
  // destructors; letting QObject's base destructor delete them after
  // catalog_'s destructor touched a freed catalog vector and corrupted the
  // heap at exit. Clear active UI pointers so ChatView destroyed() callbacks
  // cannot touch half-torn-down state.
  activeSessionId_.clear();
  registry_ = nullptr;
  windows_ = nullptr;
  thread_ = nullptr;
  taskComposer_ = nullptr;
  idePage_ = nullptr;
  if (QWidget *central = takeCentralWidget()) delete central;
  // store_ is a plain (non-QObject) ConversationStore created without a
  // parent in the ctor; without this it (and its save timer) leaked for
  // the process lifetime — flagged by LeakSanitizer at exit.
  delete store_;
  store_ = nullptr;
}

MainWindow::MainWindow(const QString &workspaceOverride, QWidget *parent) : QMainWindow(parent)
{
  settings_ = AppSettings::load(paths::settingsFile());
  RoleStore::setSettings(&settings_);
  settings_.applyDefaultHouseModel();
  saveSettings();
  apiKey_ = SecretStore::get(QStringLiteral("apiKey"), paths::secretsFile());
  ThemeManager::instance().setTheme(settings_.theme);
  BackgroundStore::instance().setFromSettings(settings_.backgroundImage, settings_.backgroundDim,
                                              settings_.backgroundFocused);
  backdrop::setLook(settings_.backgroundBlur, settings_.backgroundDim);
  backdrop::load(settings_.customBackground);
  ThemeManager::instance().applyCustom(settings_.theme);
  applyApplicationPalette(ThemeManager::instance().theme());
  lastTheme_ = ThemeManager::instance().theme();
  qApp->setFont(uiFont(13));
  store_ = new ConversationStore(paths::userDataDir());
  agent_ = new AgentLoop(store_, &settings_, this);
  registry_ = new ChatRegistry(this);
  windows_ = new WindowManager(this);
  connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
    if (store_) store_->save(); // flush any coalesced saveSoon() writes
  });
  agent_->setModelProvider([this] { return modelConfig(); });
  loadModelLimitsCache();
  setupSystemTray();
  // Background skill requirement installs keep running when Settings closes;
  // announce completion in-app and through the OS notification centre.
  connect(SkillInstallManager::instance(), &SkillInstallManager::finished, this,
          [this](const QString &label, bool ok, const QString &message, const QString &) {
            const QString title = ok ? QStringLiteral("Skill requirements installed")
                                     : QStringLiteral("Skill requirements not installed");
            const QString detail = ok
                ? QStringLiteral("Requirements installed for %1.").arg(label)
                : (message.isEmpty()
                       ? QStringLiteral("Could not install requirements for %1.").arg(label)
                       : message);
            notifyUser(title, detail, ok ? QStringLiteral("success") : QStringLiteral("error"),
                       QStringLiteral("Open skills"), QStringLiteral("settings:skills"));
          });
  updater_ = new Updater(this);
  mcp_ = new McpManager(settings_.mcpServers, this);
  agent_->setMcpManager(mcp_);
  connect(mcp_, &McpManager::serverFailed, this, [this](const QString &server, const QString &message) {
    if (settingsDialog_) settingsDialog_->setMcpAuthState(server, QStringLiteral("failed"), message);
    toast(QStringLiteral("MCP %1: %2").arg(server, message), true);
  });
  connect(mcp_, &McpManager::serverStatusChanged, this,
          [this](const QString &server, const QString &status, const QString &detail) {
            if (settingsDialog_) settingsDialog_->setMcpAuthState(server, status, detail);
          });
  connect(mcp_, &McpManager::toolsChanged, this, [this] {
    if (!settingsDialog_ || !mcp_) return;
    for (const QString &server : mcp_->serverNames())
      settingsDialog_->setMcpToolCount(server, mcp_->serverToolCount(server));
  });
  connect(mcp_, &McpManager::authFinished, this,
          [this](const QString &server, bool ok, const QString &error) {
            if (ok) {
              toast(QStringLiteral("MCP %1 signed in").arg(server), false);
            } else {
              toast(QStringLiteral("MCP %1 sign-in failed: %2")
                        .arg(server, error.isEmpty() ? QStringLiteral("cancelled") : error),
                    true);
            }
          });

  QString root = workspaceOverride;
  if (root.isEmpty()) root = settings_.lastWorkspace;
  if (root.isEmpty() || !QFileInfo(root).isDir()) root = paths::defaultWorkspace();
  workspace_.setRoot(root);
  setWorkspace(root, false);

  connect(agent_, &AgentLoop::userMessageAdded, this, [this](const QString &sessionId, const Message &message) {
    for (ThreadView *view : viewsForSession(sessionId)) view->appendUserMessage(message);
    refreshSidebar();
  });
  connect(agent_, &AgentLoop::assistantStarted, this, &MainWindow::onAssistantStarted);
  connect(agent_, &AgentLoop::textDelta, this, &MainWindow::onTextDelta);
  connect(agent_, &AgentLoop::reasoningDelta, this, &MainWindow::onReasoningDelta);
  connect(agent_, &AgentLoop::liveUsageUpdated, this,
          [this](const QString &requestId, const QJsonObject &usage, qint64 contextTokens,
                 const QString &model) {
            auto it = live_.find(requestId);
            if (it == live_.end()) return;
            if (!usage.isEmpty()) it->realUsage = usage;
            if (contextTokens > 0) it->contextTokens = contextTokens;
            if (!model.trimmed().isEmpty()) it->model = model.trimmed();
            if (it->sessionId == activeSessionId_) updateComposerStats();
          });
  connect(agent_, &AgentLoop::toolStarted, this, &MainWindow::onToolStarted);
  connect(agent_, &AgentLoop::toolFinished, this, &MainWindow::onToolFinished);
  connect(agent_, &AgentLoop::toolUpdated, this, &MainWindow::onToolUpdated);
  connect(agent_, &AgentLoop::toolOutput, this, &MainWindow::onToolOutput);
  connect(agent_, &AgentLoop::retryStatus, this, &MainWindow::onRetryStatus);
  connect(agent_, &AgentLoop::turnFinished, this, &MainWindow::onTurnFinished);
  connect(agent_, &AgentLoop::turnFailed, this, &MainWindow::onTurnFailed);
  connect(agent_, &AgentLoop::sessionChanged, this, [this](const QString &) { refreshSidebar(); });
  connect(agent_, &AgentLoop::backgroundProcessesChanged, this, [this](const QString &sessionId) {
    if (ChatView *view = owningChatView(sessionId)) refreshBackgroundBarFor(view);
  });
  connect(agent_, &AgentLoop::systemNote, this, [this](const QString &sessionId, const QString &text) {
    if (sessionId == activeSessionId_) toast(text);
  });
  connect(agent_, &AgentLoop::memoryUsed, this, [this](const QString &sessionId, const QJsonArray &facts) {
    if (sessionId != activeSessionId_ || facts.isEmpty()) return;
    QStringList parts;
    for (const QJsonValue &value : facts) {
      const QJsonObject obj = value.toObject();
      parts << QStringLiteral("[%1] %2: %3")
                   .arg(obj.value(QStringLiteral("type")).toString(),
                        obj.value(QStringLiteral("name")).toString(),
                        obj.value(QStringLiteral("data")).toString().left(80));
      if (parts.size() >= 3) break;
    }
    toast(QStringLiteral("Used memory: %1%2 — correct in Settings > Memory")
              .arg(parts.join(QStringLiteral("; ")),
                   facts.size() > 3 ? QStringLiteral(" (+%1 more)").arg(facts.size() - 3) : QString()));
  });
  // Live theme preview (Settings → Appearance card clicks) only flips
  // ThemeManager; widgets keep constructor-baked palettes from the old
  // theme (paint-based widgets repaint correctly, palette-based ones —
  // sidebar, settings fields, editors — stayed dark in light theme).
  // Remap every descendant widget's palette colors old-theme -> new-theme
  // field-by-field so the whole window switches coherently. Saving a
  // theme still goes through applySettings()/rebuildUi() as before.
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
    const Theme oldTheme = lastTheme_;
    const Theme newTheme = theme();
    lastTheme_ = newTheme;
    if (oldTheme.name == newTheme.name && oldTheme.violet.rgba() == newTheme.violet.rgba()
        && oldTheme.violetFocus.rgba() == newTheme.violetFocus.rgba()
        && oldTheme.violetHover.rgba() == newTheme.violetHover.rgba()
        && oldTheme.primary.rgba() == newTheme.primary.rgba())
      return;
    applyApplicationPalette(newTheme);
    QHash<QRgb, QColor> remap; // keyed by rgba() (QColor has no qHash)
    const auto addPair = [&remap](const QColor &from, const QColor &to) {
      if (from.isValid() && to.isValid() && !remap.contains(from.rgba()))
        remap.insert(from.rgba(), to);
    };
    addPair(oldTheme.bgLayout, newTheme.bgLayout);
    addPair(oldTheme.bgContainer, newTheme.bgContainer);
    addPair(oldTheme.bgBase, newTheme.bgBase);
    addPair(oldTheme.bgElevated, newTheme.bgElevated);
    addPair(oldTheme.bgSubtle, newTheme.bgSubtle);
    addPair(oldTheme.bgMuted, newTheme.bgMuted);
    addPair(oldTheme.bgInset, newTheme.bgInset);
    addPair(oldTheme.bgHover, newTheme.bgHover);
    addPair(oldTheme.bgActive, newTheme.bgActive);
    addPair(oldTheme.composerBg, newTheme.composerBg);
    addPair(oldTheme.fillSecondary, newTheme.fillSecondary);
    addPair(oldTheme.fillTertiary, newTheme.fillTertiary);
    addPair(oldTheme.codeBg, newTheme.codeBg);
    addPair(oldTheme.statusBg, newTheme.statusBg);
    addPair(oldTheme.heroTint, newTheme.heroTint);
    addPair(oldTheme.textPrimary, newTheme.textPrimary);
    addPair(oldTheme.textSecondary, newTheme.textSecondary);
    addPair(oldTheme.textTertiary, newTheme.textTertiary);
    addPair(oldTheme.textMuted, newTheme.textMuted);
    addPair(oldTheme.textInverse, newTheme.textInverse);
    addPair(oldTheme.border, newTheme.border);
    addPair(oldTheme.borderSecondary, newTheme.borderSecondary);
    addPair(oldTheme.borderTertiary, newTheme.borderTertiary);
    addPair(oldTheme.borderStrong, newTheme.borderStrong);
    addPair(oldTheme.primary, newTheme.primary);
    addPair(oldTheme.primaryHover, newTheme.primaryHover);
    addPair(oldTheme.primaryActive, newTheme.primaryActive);
    addPair(oldTheme.primarySoft, newTheme.primarySoft);
    addPair(oldTheme.primarySofter, newTheme.primarySofter);
    addPair(oldTheme.primaryFg, newTheme.primaryFg);
    addPair(oldTheme.violet, newTheme.violet);
    addPair(oldTheme.violetHover, newTheme.violetHover);
    addPair(oldTheme.violetFocus, newTheme.violetFocus);
    addPair(oldTheme.violetSoft, newTheme.violetSoft);
    addPair(oldTheme.accent, newTheme.accent);
    addPair(oldTheme.danger, newTheme.danger);
    addPair(oldTheme.dangerSoft, newTheme.dangerSoft);
    addPair(oldTheme.warning, newTheme.warning);
    addPair(oldTheme.warningSoft, newTheme.warningSoft);
    addPair(oldTheme.success, newTheme.success);
    addPair(oldTheme.successSoft, newTheme.successSoft);
    addPair(oldTheme.info, newTheme.info);
    addPair(oldTheme.infoSoft, newTheme.infoSoft);
    addPair(oldTheme.selection, newTheme.selection);
    addPair(oldTheme.scrollbar, newTheme.scrollbar);
    addPair(oldTheme.shadowSm, newTheme.shadowSm);
    addPair(oldTheme.shadowMd, newTheme.shadowMd);
    addPair(oldTheme.shadowLg, newTheme.shadowLg);

    static const QPalette::ColorRole kRoles[] = {
        QPalette::Window,    QPalette::Base,        QPalette::Text,     QPalette::WindowText,
        QPalette::Button,    QPalette::ButtonText,  QPalette::Highlight, QPalette::HighlightedText,
        QPalette::PlaceholderText, QPalette::AlternateBase};
    static const QPalette::ColorGroup kGroups[] = {QPalette::Active, QPalette::Inactive,
                                                   QPalette::Disabled};
    for (QWidget *widget : findChildren<QWidget *>()) {
      QPalette pal = widget->palette();
      bool dirty = false;
      for (const QPalette::ColorRole role : kRoles) {
        for (const QPalette::ColorGroup group : kGroups) {
          const QColor c = pal.color(group, role);
          const auto it = remap.constFind(c.rgba());
          if (it != remap.constEnd() && it.value() != c) {
            pal.setColor(group, role, it.value());
            dirty = true;
          }
        }
      }
      if (dirty)
        widget->setPalette(pal);
    }
  });
  connect(agent_, &AgentLoop::compactionStarted, this,
          [this](const QString &sessionId, bool) {
    ChatView *owner = owningChatView(sessionId);
    if (!owner) return;
    owner->updateComposerForSelf();
    updatePanelsForSession(sessionId);
    if (owner == activeChatView() && sessionId == activeSessionId_)
      toast(QStringLiteral("Compacting context…"));
  });
  connect(agent_, &AgentLoop::compactionFailed, this,
          [this](const QString &sessionId, bool automatic, const QString &error, int removed) {
            Q_UNUSED(removed);
            ChatView *owner = owningChatView(sessionId);
            if (!owner) return;
            owner->updatePanelsForSelf();
            if (!automatic && (owner == activeChatView() || sessionId == sideSessionId_)) {
              toast(QStringLiteral("Compaction failed: %1").arg(error), true);
            }
          });
  connect(agent_, &AgentLoop::compactionFinished, this,
          [this](const QString &sessionId, bool automatic, int removed, bool summarized) {
    refreshViewForSession(sessionId);
    refreshSidebar();
    if (automatic) {
      if (removed > 0) {
        toast(QStringLiteral("Context compacted - %1 earlier messages summarized to fit the context window")
                  .arg(removed));
      }
      return;
    }
    if (removed <= 0) {
      toast(summarized ? QStringLiteral("Context compacted by the engine")
                       : QStringLiteral("Nothing to compact yet"));
    } else {
      toast(QStringLiteral("Compacted %1 messages%2").arg(removed).arg(
          summarized ? QStringLiteral(" into a summary")
                     : QStringLiteral(" (no model summary available)")));
    }
  });
  connect(agent_, &AgentLoop::goalChanged, this, [this](const QString &sessionId) {
    refreshSidebar();
    updatePanelsForSession(sessionId);
    ChatView *owner = owningChatView(sessionId);
    if (owner && owner != activeChatView()) setSessionAttention(sessionId, true);
  });
  connect(agent_, &AgentLoop::todosChanged, this, [this](const QString &sessionId) {
    updatePanelsForSession(sessionId);
  });
  connect(agent_, &AgentLoop::approvalRequested, this,
          [this](const QString &sessionId, const QString &toolCallId, const QString &kind, const QString &description) {
            approvalQueue_[sessionId].append(PendingApprovalUi{toolCallId, kind, description});
            updatePanelsForSession(sessionId);
            ChatView *owner = owningChatView(sessionId);
            if (owner && owner != activeChatView()) setSessionAttention(sessionId, true);
            refreshSidebar();
          });
  connect(agent_, &AgentLoop::questionAsked, this,
          [this](const QString &sessionId, const QString &toolCallId, const QJsonArray &questions) {
            questionQueue_[sessionId].append(PendingQuestionUi{toolCallId, questions});
            updatePanelsForSession(sessionId);
            ChatView *owner = owningChatView(sessionId);
            if (owner && owner != activeChatView()) setSessionAttention(sessionId, true);
            refreshSidebar();
          });
  connect(agent_, &AgentLoop::planProposed, this,
          [this](const QString &sessionId, const QString &toolCallId, const QString &planMarkdown) {
            planQueue_[sessionId].append(PendingPlanUi{toolCallId, planMarkdown});
            updatePanelsForSession(sessionId);
            ChatView *owner = owningChatView(sessionId);
            if (owner && owner != activeChatView()) setSessionAttention(sessionId, true);
            refreshSidebar();
          });
  connect(agent_, &AgentLoop::backgroundDraftGenerated, this,
          [this](const QString &stagedName, const QString &prompt, bool usedReference) {
            Q_UNUSED(prompt);
            // Generated drafts are never saved automatically: open the
            // Appearance page with the draft previewed so the user can
            // choose Save changes or Cancel.
            showSettingsTab(QStringLiteral("appearance"));
            if (!settingsDialog_) {
              BackgroundStore::instance().discardStaged(stagedName);
              return;
            }
            settingsDialog_->adoptBackgroundDraft(
                stagedName,
                usedReference
                    ? QStringLiteral("Assistant-edited draft ready. Choose Save changes to keep it.")
                    : QStringLiteral("Assistant-generated draft ready. Choose Save changes to keep it."));
          });

  setWindowTitle(QStringLiteral("LazyCode"));
  setWindowIcon(appIcon());
  setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
  setMinimumSize(980, 620);
  resize(1360, 860);

  loadProjects();
  buildUi();
  connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
    for (QWidget *w = now; w; w = w->parentWidget()) {
      if (auto *view = qobject_cast<ChatView *>(w)) {
        view->activate();
        break;
      }
    }
  });
  if (!settings_.onboarded) {
    // The AuthWindow in main() is the onboarding surface (Electron parity);
    // reaching the shell means sign-in completed, so record it silently.
    settings_.onboarded = true;
    saveSettings();
  }
  loadAutomations();
  automationTimer_ = new QTimer(this);
  automationTimer_->setInterval(30000);
  connect(automationTimer_, &QTimer::timeout, this, [this] {
    if (usingServiceSchedules_ && serviceClient_ && serviceClient_->isConnected()) return;
    const QDateTime now = QDateTime::currentDateTime();
    for (const QJsonValue &value : automations_) {
      const QJsonObject item = value.toObject();
      if (!automationDue(item, now)) continue;
      runAutomation(item.value(QStringLiteral("id")).toString());
      break;
    }
  });
  automationTimer_->start();
  liveStatsTimer_ = new QTimer(this);
  liveStatsTimer_->setInterval(250);
  connect(liveStatsTimer_, &QTimer::timeout, this, [this] { updateComposerStats(); });
  restoreWindowState();
  windows_->restoreState();
  refreshSidebar();
  refreshHome();
  refreshStatus();
  agent_->restoreGoalWakeups();
  // DSH activation: goals are disarmed at startup. An interrupted active
  // goal does NOT continue on its own after relaunch; it rearms when the
  // user sends a message in that task, runs /goal resume, or uses the goal
  // bar. (The Electron build auto-resumed once here — that silent
  // continuation across restarts is exactly the leak DSH fences against.)
  home_->focusInput();
  // Defer MCP server starts (each blocks up to 5s on waitForStarted) until
  // after the first paint instead of stalling window show.
  QTimer::singleShot(0, this, [this] { mcp_->start(); });
  initService();
  QTimer::singleShot(4000, this, [this] { checkForUpdates(false); });
  // Electron updater.start(): re-check every 6 hours for the session.
  updateTimer_ = new QTimer(this);
  updateTimer_->setInterval(6 * 60 * 60 * 1000);
  connect(updateTimer_, &QTimer::timeout, this, [this] { checkForUpdates(false); });
  updateTimer_->start();
  // First-run legal gate (skipped when this Terms version was accepted,
  // and under screenshot/test overrides).
  QTimer::singleShot(0, this, [this] { maybePromptTermsAcceptance(); });
}

namespace {

// Root surface of the main window. With a custom background it paints the
// sharp wallpaper across the whole window; otherwise it keeps the solid
// layout colour. Every child surface is transparent or paints a frosted slice
// of the same wallpaper on top.
class BackdropRoot : public QWidget {
public:
  explicit BackdropRoot(QWidget *parent = nullptr) : QWidget(parent)
  {
    setAutoFillBackground(false);
    repaintOnThemeChange(this);
    backdrop::setRoot(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    if (backdrop::active()) { backdrop::paintWindow(this, painter); return; }
    painter.fillRect(rect(), theme().bgLayout);
  }
};

// Task page sheet: transparent so the sharp wallpaper (or the root's solid
// layout colour in normal themes) shows through in empty areas.
class BackdropPage : public QWidget {
public:
  explicit BackdropPage(QWidget *parent = nullptr) : QWidget(parent)
  {
    setAutoFillBackground(false);
    repaintOnThemeChange(this);
  }
};

} // namespace

void MainWindow::buildUi()
{
  auto *central = new BackdropRoot(this);

  auto *outer = new QVBoxLayout(central);
  outerLayout_ = outer;
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  titleBar_ = new TitleBar(central);
  connect(titleBar_, &TitleBar::backRequested, this, &MainWindow::goBack);
  connect(titleBar_, &TitleBar::forwardRequested, this, &MainWindow::goForward);
  connect(titleBar_, &TitleBar::ideRequested, this, [this] {
    if (ideActive_) leaveIde(); else showIde();
  });
  connect(titleBar_, &TitleBar::menuRequested, this, &MainWindow::showMenu);
  connect(titleBar_, &TitleBar::sidebarToggleRequested, this, [this] {
    if (sidebar_) sidebar_->setCollapsed(!sidebar_->isCollapsed());
  });
  outer->addWidget(titleBar_);

  auto *body = new QHBoxLayout;
  bodyLayout_ = body;
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(0);

  sidebar_ = new Sidebar(central);
  sidebar_->setWidth(settings_.sidebarWidth);
  connect(sidebar_, &Sidebar::newTaskRequested, this, &MainWindow::newTask);
  connect(sidebar_, &Sidebar::inboxRequested, this, [this] { openInbox(); });
  connect(sidebar_, &Sidebar::automationsRequested, this, [this] {
    if (sidebar_) sidebar_->setView(QStringLiteral("automations"));
    leaveTeamModeForNavigation();
  });
  connect(sidebar_, &Sidebar::automationNewRequested, this, &MainWindow::newAutomation);
  connect(sidebar_, &Sidebar::automationRunRequested, this, &MainWindow::runAutomation);
  connect(sidebar_, &Sidebar::automationToggleRequested, this, &MainWindow::toggleAutomation);
  connect(sidebar_, &Sidebar::automationDeleteRequested, this, &MainWindow::deleteAutomation);
  connect(sidebar_, &Sidebar::automationEditRequested, this, &MainWindow::editAutomation);
  connect(sidebar_, &Sidebar::fileOpenRequested, this, &MainWindow::openFile);
  connect(sidebar_, &Sidebar::fileOpenFolderRequested, this, [this](const QString &relative) {
    const QString path = workspace_.resolve(relative);
    if (!path.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(path));
  });
  // explorer.js context menu actions.
  connect(sidebar_, &Sidebar::fileActionRequested, this,
          [this](const QString &action, const QString &relative, bool isDirectory) {
    Q_UNUSED(isDirectory);
    const QString absolute = workspace_.resolve(relative);
    if (absolute.isEmpty()) return;
    const QFileInfo info(absolute);
    if (action == QStringLiteral("reveal")) {
      QDesktopServices::openUrl(QUrl::fromLocalFile(info.absolutePath()));
      return;
    }
    if (action == QStringLiteral("rename")) {
      bool accepted = false;
      const QString next = glassGetText(this, QStringLiteral("Rename"),
                                        QStringLiteral("New name"), info.fileName(), &accepted);
      if (!accepted || next.trimmed().isEmpty() || next.trimmed() == info.fileName()) return;
      const QString target = info.absolutePath() + QLatin1Char('/') + next.trimmed();
      if (QFileInfo::exists(target)) {
        toast(QStringLiteral("A file with that name already exists"), true);
        return;
      }
      if (!QFile::rename(absolute, target)) {
        toast(QStringLiteral("Rename failed"), true);
        return;
      }
      sidebar_->setWorkspace(workspace_.root());
      toast(QStringLiteral("Renamed to ") + next.trimmed());
      return;
    }
    if (action == QStringLiteral("delete")) {
      if (!glassConfirm(this, QStringLiteral("Move to trash"),
                        QStringLiteral("Move \"%1\" to the trash?").arg(info.fileName()),
                        QStringLiteral("Move to trash"), true)) return;
      if (!QFile::moveToTrash(absolute)) {
        toast(QStringLiteral("Could not move to trash"), true);
        return;
      }
      sidebar_->setWorkspace(workspace_.root());
      toast(QStringLiteral("Moved to trash"));
    }
  });
  connect(sidebar_, &Sidebar::searchRequested, this, &MainWindow::showPalette);
  connect(sidebar_, &Sidebar::projectSwitchRequested, this, &MainWindow::showProjectSwitcher);
  connect(sidebar_, &Sidebar::projectAddRequested, this, &MainWindow::addWorkspace);
  connect(sidebar_, &Sidebar::taskSearchActiveChanged, this, [this](bool active) {
    chatSearchActive_ = active;
    // Build message-text haystacks for the first active search, then filter;
    // drop them as soon as search closes so they do not linger in RAM.
    if (!active) sidebarSearchCache_.clear();
    refreshSidebar();
  });
  connect(sidebar_, &Sidebar::taskActivated, this, [this](const QString &id) {
    // Role chats under a team workspace open in Team Mode's role chat view,
    // not as ordinary chat tasks.
    if (teamRunner_ && teamPage_) {
      if (Session *session = store_->find(id)) {
        const QString roleId = session->extra.value(QStringLiteral("teamRoleId")).toString();
        const QString projectId = session->extra.value(QStringLiteral("teamProjectId")).toString();
        if (!roleId.isEmpty() && !projectId.isEmpty()) {
          if (teamRunner_->project().id != projectId) teamRunner_->openProject(projectId);
          if (teamRunner_->project().id == projectId) {
            if (pages_->currentWidget() != teamPage_) teamReturnPage_ = pages_->currentWidget();
            if (sidebar_) sidebar_->setTeamModeActive(true);
            pages_->setCurrentWidget(teamPage_);
            teamPage_->showRoleChat(roleId);
            return;
          }
        }
      }
    }
    openSession(id);
  });
  connect(sidebar_, &Sidebar::taskMenuRequested, this,
          [this](const QString &id, const QPoint &position) { showTaskMenuFor(id, position); });
  connect(sidebar_, &Sidebar::taskRenamed, this,
          [this](const QString &id, const QString &title) {
            Session *session = store_->find(id);
            if (!session) return;
            const QString next = title.trimmed().left(60);
            if (next.isEmpty() || next == session->title) return;
            session->title = next;
            store_->save();
            if (id == activeSessionId_) refreshTask();
            refreshSidebar();
          });
  connect(sidebar_, &Sidebar::projectNewRequested, this, [this](const QString &root) {
    if (!root.isEmpty() && root != workspace_.root()) setWorkspace(root, true);
    newTask();
  });
  connect(sidebar_, &Sidebar::projectMenuRequested, this,
          [this](const QString &rootOrKey, const QPoint &position) {
            showProjectMenuAt(rootOrKey, position);
          });
  connect(sidebar_, &Sidebar::taskAction, this, [this](const QString &id, const QString &action) {
    Session *session = store_->find(id);
    if (!session) return;
    if (action == QStringLiteral("pin")) session->pinned = !session->pinned;
    else if (action == QStringLiteral("archive")) session->archived = true;
    else if (action == QStringLiteral("delete")) {
      removeSessionCascade(id);
      store_->save();
      refreshSidebar();
      return;
    } else return;
    store_->save();
    refreshSidebar();
  });
  connect(sidebar_, &Sidebar::profileRequested, this, [this] { showProfileMenu(sidebar_->profileRowWidget()); });
  connect(sidebar_, &Sidebar::settingsRequested, this, [this] { showSettings(); });
  connect(sidebar_, &Sidebar::collapseRequested, this, [this] { sidebar_->setCollapsed(true); });
  body->addWidget(sidebar_);

  // .main is a plain bg-layout area: no card, no border.
  auto *card = new QWidget(central);
  card->setMinimumWidth(360);
  card->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  auto *cardLayout = new QVBoxLayout(card);
  cardLayout->setContentsMargins(0, 0, 0, 0);
  cardLayout->setSpacing(0);
  pages_ = new QStackedWidget(card);
  home_ = new HomeView(pages_);
  home_->setAnimationsEnabled(settings_.animations);
  home_->setSendKey(settings_.sendKey);
  setUiAnimationsEnabled(settings_.animations);
  setTimelineDetailMode(settings_.timelineDetail);
  connect(home_, &HomeView::submitted, this, &MainWindow::submitFromHome);
  connect(home_, &HomeView::projectRequested, this, &MainWindow::showProjectSwitcher);
  connect(home_, &HomeView::openFolderRequested, this, &MainWindow::openProject);
  connect(home_, &HomeView::modelRequested, this, [this] { showSettingsTab(QStringLiteral("models")); });
  if (Composer *composer = home_->composer()) {
    composer->setModelCatalog(&catalog_);
    attachAttachmentResolver(composer);
    composer->setPermissions(settings_.permissionRead, settings_.permissionWrite,
                             settings_.permissionCommands);
    composer->setModelOptions(QStringList{sessionModelFor(settings_)} + settings_.recentModels);
    connect(composer, &Composer::permissionsChanged, this, &MainWindow::updatePermissions);
    connect(composer, &Composer::settingsRequested, this, [this] { showSettingsTab(QStringLiteral("permissions")); });
    connect(composer, &Composer::modelSelected, this, &MainWindow::selectModel);
    connect(composer, &Composer::providerModelSelected, this, &MainWindow::selectProviderModel);
    connect(composer, &Composer::reasoningChanged, this, &MainWindow::onReasoningLevel);
    connect(composer, &Composer::modelSettingsRequested, this, [this] { showSettingsTab(QStringLiteral("models")); });
    connect(composer, &Composer::modelPickerOpened, this, &MainWindow::fetchPickerModels);
    connect(composer, &Composer::favouritesChanged, this, [this](const QStringList &favourites) {
      settings_.favoriteModels = favourites;
      catalog_.setFavorites(favourites);
      saveSettings();
    });
    connect(composer, &Composer::commandRequested, this, &MainWindow::handleCommand);
    connect(composer, &Composer::skillRequested, this,
            [this, composer](const QString &name, const QString &argument) {
              handleSkillRequest(composer, name, argument);
            });
  }
  pages_->addWidget(home_);
  buildTaskView();
  pages_->addWidget(taskView_);
  teamRunner_ = new TeamRunner(store_, &settings_, &catalog_, this);
  teamRunner_->setAutonomousRetry(true);
  teamRunner_->setMcpManager(mcp_);
  teamRunner_->setEndpointApiKey([this] { return endpointApiKey(); });
  teamRunner_->setContextLimit([this](const QString &model) { return contextLimitForModel(model); });
  teamRunner_->setPreviewHandler(
      [this](const QString &sessionId, const QString &workspaceRoot, const QString &name,
             const QJsonObject &args) {
        return previewTool(sessionId, workspaceRoot, name, args);
      });
  const auto refreshTeamTitles = [this] {
    teamProjectTitles_.clear();
    for (const TeamProject &project : TeamProjectStore::load())
      teamProjectTitles_.insert(project.id, project.name);
  };
  refreshTeamTitles();
  connect(teamRunner_, &TeamRunner::projectSaved, this, [this, refreshTeamTitles] {
    refreshTeamTitles();
    refreshSidebar();
  });
  connect(teamRunner_, &TeamRunner::notifyUser, this, [this](const QString &text) {
    notifyUser(QStringLiteral("Team Mode"), text, QStringLiteral("bot"),
               QStringLiteral("Open team chat"), QStringLiteral("team:chat"));
  });
  // A team left Running when the app last closed resumes in the background.
  teamRunner_->resumeRunningProjects();
  teamPage_ = new TeamPage(pages_, &catalog_, [this] { fetchPickerModels(); }, teamRunner_);
  pages_->addWidget(teamPage_);
  idePage_ = new IdePage(pages_);
  pages_->addWidget(idePage_);
  idePage_->setAiChatFactory([this](const QString &root, QWidget *parent) -> QWidget * {
    return createIdeChatView(root, parent);
  });
  connect(idePage_, &IdePage::backRequested, this, &MainWindow::leaveIde);
  connect(idePage_, &IdePage::workspaceRootChanged, this, [this](const QString &root) {
    if (root.isEmpty()) {
      if (!workspace_.root().isEmpty()) setWorkspace(QString(), false);
      return;
    }
    if (!workspace_.root().isEmpty()
        && QDir::cleanPath(root) == QDir::cleanPath(workspace_.root())) return;
    setWorkspace(root, true);
  });
  connect(idePage_, &IdePage::signInRequested, this, &MainWindow::promptWebsiteSignIn);
  connect(idePage_, &IdePage::signOutRequested, this, &MainWindow::signOutAndRestart);
  connect(idePage_, &IdePage::agentSettingsRequested, this, [this] {
    showSettingsTab(QStringLiteral("general"));
  });
  connect(idePage_, &IdePage::newAiChatRequested, this, [this](const QString &root) {
    resetIdeChatForRoot(root);
  });
  connect(idePage_, &IdePage::sendPromptToAiChatRequested, this,
          [this](const QString &root, const QString &prompt) {
            if (root.isEmpty() || prompt.trimmed().isEmpty()) return;
            const QString id = ensureIdeChatSession(root);
            if (id.isEmpty()) return;
            if (idePage_) idePage_->showAiChatPanel();
            submitForSession(id, prompt, QStringLiteral("agent"), {}, false);
          });
  connect(idePage_, &IdePage::statusMessage, this, [this](const QString &message) {
    if (!message.isEmpty()) toast(message);
  });
  pascalPage_ = new pascal::PascalPage(pages_);
  pages_->addWidget(pascalPage_);
  connect(pascalPage_, &pascal::PascalPage::backRequested, this, &MainWindow::leavePascal);
  connect(pascalPage_, &pascal::PascalPage::statusMessage, this, [this](const QString &message) {
    if (!message.isEmpty()) toast(message);
  });
  connect(sidebar_, &Sidebar::teamRequested, this, [this] {
    if (pascalActive_) leavePascal();
    if (pages_->currentWidget() != teamPage_)
      teamReturnPage_ = pages_->currentWidget();
    if (sidebar_) sidebar_->setTeamModeActive(true);
    pages_->setCurrentWidget(teamPage_);
    if (teamPage_) teamPage_->showWorkspace();
  });
   connect(sidebar_, &Sidebar::projectSelected, this, [this](const QString &root) {
     if (root.isEmpty() || root == workspace_.root()) return;
     setWorkspace(root, true);
     QString latestId;
     qint64 latestTime = 0;
     for (Session *session : store_->ordered()) {
       if (session->workspace == root && session->updatedAt > latestTime) {
         latestTime = session->updatedAt;
         latestId = session->id;
       }
     }
     if (!latestId.isEmpty()) openTask(latestId);
     else newTask();
   });
   // Clicking a team workspace folder in Projects opens that team's chat
   // workspace (the board stays one click away from the header/sidebar).
   connect(sidebar_, &Sidebar::teamProjectClicked, this, [this](const QString &key) {
    if (!teamRunner_ || !teamPage_) return;
    if (pascalActive_) leavePascal();
    QString projectId;
    QString root;
    for (const TeamProject &project : teamRunner_->projects()) {
      if (project.id == key) {
        projectId = project.id;
        root = project.folder;
        break;
      }
    }
    if (projectId.isEmpty()) {
      for (const TeamProject &project : teamRunner_->projects()) {
        if (project.folder == key) {
          projectId = project.id;
          root = project.folder;
          break;
        }
      }
    }
    if (projectId.isEmpty()) return;
    if (teamRunner_->project().id != projectId) teamRunner_->openProject(projectId);
    if (teamRunner_->project().id != projectId) return;
    if (!root.isEmpty() && root != workspace_.root()) setWorkspace(root, true);
    if (pages_->currentWidget() != teamPage_) teamReturnPage_ = pages_->currentWidget();
    if (sidebar_) sidebar_->setTeamModeActive(true);
    pages_->setCurrentWidget(teamPage_);
    teamPage_->showWorkspace();
  });
  pages_->setCurrentWidget(home_);
  // Warm the OpenCode/Antigravity model lists now (async spawn, TTL-cached):
  // the first picker open then shows them immediately instead of racing the
  // `<cli> models` processes and flashing a blank tab.
  fetchPickerModels();
  cardLayout->addWidget(pages_);
  body->addWidget(card, 1);

  context_ = new ContextPanel(central);
  context_->hide();
  connect(context_, &ContextPanel::closeRequested, this, [this] { context_->hide(); });
  connect(context_, &ContextPanel::becameVisible, this, [this] { applyPanelWidths(); });
  connect(context_, &ContextPanel::activeFileChanged, this, [this](const QString &path) {
    if (path.isEmpty() || workspace_.root().isEmpty()) {
      sidebar_->setActiveFile(QString());
    } else {
      sidebar_->setActiveFile(QDir(workspace_.root()).relativeFilePath(path));
    }
  });
  connect(context_, &ContextPanel::toastRequested, this, [this](const QString &message, bool error) {
    toast(message, error);
  });
  connect(context_, &ContextPanel::reviewCommentRequested, this, [this](const QString &prompt) {
    if (!taskComposer_) return;
    const QString existing = taskComposer_->text().trimmed();
    taskComposer_->setText(existing.isEmpty() ? prompt : existing + QStringLiteral("\n\n") + prompt);
    taskComposer_->focusInput();
    toast(QStringLiteral("Comment added to composer"), false);
  });
  connect(context_, &ContextPanel::revertRequested, this, [this](const QString &changeId) {
    if (activeSessionId_.isEmpty()) return;
    store_->revertChange(activeSessionId_, changeId);
    refreshTask();
    refreshSidebar();
    showEnvironmentPanel();
    toast(QStringLiteral("Change reverted"));
  });
  connect(context_, &ContextPanel::fileSaved, this, [this](const QString &path, const QString &before,
                                                           const QString &after) {
    if (!activeSessionId_.isEmpty() && !workspace_.root().isEmpty()) {
      const QString relative = QDir(workspace_.root()).relativeFilePath(path);
      store_->addChange(activeSessionId_, relative, before, after);
      refreshSidebar();
      refreshTask();
    }
    toast(QStringLiteral("Saved ") + QFileInfo(path).fileName());
  });
  // Swarm monitor (right side, left of the context panel): hidden until the
  // active task has workers or the user toggles it with Ctrl+Shift+A.
  swarmPanel_ = new SwarmPanel(central);
  swarmPanel_->setFixedWidth(340);
  swarmPanel_->hide();
  body->addWidget(swarmPanel_);
  connect(swarmPanel_, &SwarmPanel::closeRequested, this, [this] {
    if (swarmPanel_) swarmPanel_->hide();
  });
  connect(swarmPanel_, &SwarmPanel::openAgentRequested, this,
          [this](const QString &sessionId) { openWorkerTranscript(sessionId); });
  if (agent_ && agent_->swarm()) {
    SwarmManager *swarm = agent_->swarm();
    swarmPanel_->setManager(swarm);
    swarmPanel_->setSwarmId(activeSwarmId_);
    disconnect(swarm, &SwarmManager::agentSpawned, this, nullptr);
    connect(swarm, &SwarmManager::agentSpawned, this, [this, swarm](const QString &agentId) {
      if (swarm->swarmIdForAgent(agentId) == activeSwarmId_) showSwarmPanel();
    });
  }
  if (swarmPanel_) {
    // Agent-tool children (task sessions) appear beside swarm workers so the
    // side panel lists every running and finished child with a stop button.
    swarmPanel_->setTaskChildrenProvider([this]() -> QVector<TaskChildRow> {
      QVector<TaskChildRow> rows;
      if (!store_ || activeSessionId_.isEmpty()) return rows;
      for (const Session &s : store_->sessions()) {
        if (s.extra.value(QStringLiteral("subagentParent")).toString() != activeSessionId_) continue;
        if (s.extra.contains(QStringLiteral("btwParent"))) continue;
        TaskChildRow row;
        row.sessionId = s.id;
        row.label = s.extra.value(QStringLiteral("subagentDescription")).toString(s.title);
        if (row.label.isEmpty()) row.label = s.title;
        row.role = s.extra.value(QStringLiteral("swarmRole")).toString(QStringLiteral("general-purpose"));
        const bool running = agent_ && agent_->isRunning(s.id);
        QString state = s.extra.value(QStringLiteral("subagentStatus")).toString();
        if (running) state = QStringLiteral("running");
        else if (state.isEmpty()) state = QStringLiteral("completed");
        row.state = state;
        row.active = running;
        row.currentAction = s.extra.value(QStringLiteral("subagentCurrentTool")).toString();
        for (const Message &m : s.messages) {
          if (m.isAssistant()) row.tokens += tokenUsageFromJson(m.usage).total();
        }
        row.elapsedMs = s.updatedAt > s.createdAt ? s.updatedAt - s.createdAt : 0;
        rows.append(row);
      }
      return rows;
    });
    connect(swarmPanel_, &SwarmPanel::cancelTaskChildRequested, this,
            [this](const QString &sessionId) {
              if (agent_ && !sessionId.isEmpty()) agent_->cancelSession(sessionId);
            });
    if (agent_) {
      connect(agent_, &AgentLoop::sessionChanged, this, [this](const QString &) {
        if (swarmPanel_) swarmPanel_->scheduleRefresh();
        updateActivitySidebar();
      });
      connect(agent_, &AgentLoop::toolStarted, this, [this](const QString &, const ToolCall &) {
        if (swarmPanel_) swarmPanel_->scheduleRefresh();
        updateActivitySidebar();
      });
      connect(agent_, &AgentLoop::toolFinished, this, [this](const QString &, const ToolCall &) {
        if (swarmPanel_) swarmPanel_->scheduleRefresh();
        updateActivitySidebar();
      });
      connect(agent_, &AgentLoop::turnFinished, this, [this](const QString &, const QString &) {
        if (swarmPanel_) swarmPanel_->scheduleRefresh();
        updateActivitySidebar();
      });
      connect(agent_, &AgentLoop::turnFailed, this,
              [this](const QString &, const QString &, const QString &, bool) {
                if (swarmPanel_) swarmPanel_->scheduleRefresh();
                updateActivitySidebar();
              });
    }
  }

  contextHandle_ = new PanelResizeHandle(central);
  contextHandle_->hide();
  static_cast<PanelResizeHandle *>(contextHandle_)->onDrag = [this](int dx) {
    if (!context_) return;
    const int maxW = maxSidePanelWidth(preview_ && preview_->isVisible());
    context_->setMaximumWidth(qMax(300, maxW));
    context_->setFixedWidth(qBound(300, context_->width() - dx, qMax(300, maxW)));
  };
  static_cast<PanelResizeHandle *>(contextHandle_)->onRelease = [this] {
    if (!context_) return;
    settings_.contextPanelWidth = context_->width();
    saveSettings();
  };
  body->addWidget(contextHandle_);
  body->addWidget(context_);

  previewHandle_ = new PanelResizeHandle(central);
  previewHandle_->hide();
  static_cast<PanelResizeHandle *>(previewHandle_)->onDrag = [this](int dx) {
    if (!preview_) return;
    const int maxW = maxSidePanelWidth(false);
    preview_->setMaximumWidth(qMax(260, maxW));
    preview_->setFixedWidth(qBound(260, preview_->width() - dx, qMax(260, maxW)));
  };
  static_cast<PanelResizeHandle *>(previewHandle_)->onRelease = [this] {
    if (!preview_) return;
    settings_.previewPanelWidth = preview_->width();
    saveSettings();
  };
  body->addWidget(previewHandle_);

  // PreviewPanel is built lazily on first use (ensurePreviewPanel); a
  // hidden placeholder holds its layout slot until then.
  previewPlaceholder_ = new QWidget(central);
  previewPlaceholder_->hide();
  agent_->setPreviewHandler([this](const QString &sessionId, const QString &workspaceRoot,
                                   const QString &name, const QJsonObject &arguments) {
    return previewTool(sessionId, workspaceRoot, name, arguments);
  });
  agent_->setAppHandler([this](const QString &sessionId, const QString &workspaceRoot,
                               const QString &name, const QJsonObject &arguments) {
    return appTool(sessionId, workspaceRoot, name, arguments);
  });
  terminal_ = new TerminalPanel(central);
  terminal_->setFixedHeight(276);
  terminal_->hide();
  connect(static_cast<TerminalPanel *>(terminal_), &TerminalPanel::closeRequested, this, [this] {
    static_cast<TerminalPanel *>(terminal_)->closeSession();
    terminal_->hide();
  });
  connect(static_cast<TerminalPanel *>(terminal_), &TerminalPanel::toastRequested,
          this, [this](const QString &message, bool error) { toast(message, error); });
  body->addWidget(previewPlaceholder_);

  // Docked right-side Activity sidebar (Tasks/Todos, Subagents & Swarms,
  // Background Running Terminals) with splash-minimize orb. It lives inside
  // the chat page's layout beside SplitArea so opening it shrinks the chat
  // (transcript, tabs and composer) instead of covering them.
  activitySidebar_ = new ActivitySidebar(taskView_);
  activitySidebar_->attachOrbHost(central);
  activitySidebar_->setTopInset(metrics::titlebarHeight + 4);
  if (auto *taskLayout = qobject_cast<QHBoxLayout *>(taskView_->layout()))
    taskLayout->addWidget(activitySidebar_);
  activitySidebar_->setMinimized(true, false);
  activitySidebar_->hide();
  connect(activitySidebar_, &ActivitySidebar::openAgentRequested, this,
          [this](const QString &sessionId) { openWorkerTranscript(sessionId); });
  connect(activitySidebar_, &ActivitySidebar::stopTerminalRequested, this,
          [this](const ActivityTerminalItem &item) {
            if (!item.processId.isEmpty() && agent_) {
              agent_->stopBackgroundProcess(item.processId);
            } else if (item.isMainTerminal && terminal_) {
              static_cast<TerminalPanel *>(terminal_)->closeSession();
              terminal_->hide();
            }
            updateActivitySidebar();
          });
  connect(activitySidebar_, &ActivitySidebar::openMainTerminalRequested, this, [this] {
    if (terminal_ && !terminal_->isVisible()) toggleTerminal();
    else if (terminal_) terminal_->raise();
  });
  connect(activitySidebar_, &ActivitySidebar::minimizedChanged, this, [this](bool) {
    applyPanelWidths();
    applyConversationWidths();
  });
  if (!activityPollTimer_) {
    activityPollTimer_ = new QTimer(this);
    activityPollTimer_->setInterval(1000);
    connect(activityPollTimer_, &QTimer::timeout, this, [this] {
      if (activitySidebar_ && !activeSessionId_.isEmpty()) updateActivitySidebar();
    });
  }
  activityPollTimer_->start();
  if (agent_) {
    connect(agent_, &AgentLoop::backgroundProcessesChanged, this, [this](const QString &) {
      updateActivitySidebar();
    });
    if (agent_->swarm()) {
      connect(agent_->swarm(), &SwarmManager::agentSpawned, this, [this](const QString &) {
        updateActivitySidebar();
      });
      connect(agent_->swarm(), &SwarmManager::agentFinished, this, [this](const AgentResult &) {
        updateActivitySidebar();
      });
    }
  }

  // Bottom Docker tool window (JetBrains-style): opened from the Docker
  // button, height drag-resized from its top edge and persisted.
  // DockerPanel is built lazily on first open (ensureDockerPanel).
  dockerPlaceholder_ = new QWidget(central);
  dockerPlaceholder_->hide();

  outer->addLayout(body, 1);
  outer->addWidget(dockerPlaceholder_);

  // The Electron shell ends with a 24px status bar (.statusbar).
  auto *status = new StatusStrip(central);
  statusBar_ = status;
  status->onNotifications = [this, status] {
    showNotifications(status->mapToGlobal(QPoint(status->width() - 20, -4)));
  };
  status->onConnection = [this] { showSettingsTab(QStringLiteral("models")); };
  status->onWorkspace = [this, status] { showProjectMenu(workspace_.root(), status); };
  status->onBranch = [this, status] { showBranchInfo(status); };
  status->onChanges = [this, status] { showChangesPopover(); };
  outer->addWidget(status);
  status->hide();

  setCentralWidget(central);
  applyBackdropToUi();

  notificationCenter_ = new NotificationCenter(central);
  connect(notificationCenter_, &NotificationCenter::actionTriggered, this,
          &MainWindow::handleNotificationAction);
  // Startup splash, faded out once the shell is laid out.
  auto *boot = new BootOverlay(central);
  boot->setAnimationsEnabled(settings_.animations);
  boot->setGeometry(central->rect());
  boot->raise();
  boot_ = boot;
  boot->finish(250);
  connect(boot, &QObject::destroyed, this, [this] { boot_ = nullptr; });
  notificationCenter_->setAnchorMargin(18);
  notificationCenter_->reposition();
  notificationCenter_->show();
  notificationCenter_->raise();

  auto *paletteShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+K")), central);
  connect(paletteShortcut, &QShortcut::activated, this, &MainWindow::showPalette);
  auto *quickOpenShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+P")), central);
  connect(quickOpenShortcut, &QShortcut::activated, this, &MainWindow::showQuickOpen);
  auto *newTaskShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+N")), central);
  connect(newTaskShortcut, &QShortcut::activated, this, &MainWindow::newTask);
  auto *settingsShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+,")), central);
  connect(settingsShortcut, &QShortcut::activated, this, &MainWindow::showSettings);
  auto *sidebarShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+B")), central);
  connect(sidebarShortcut, &QShortcut::activated, this, [this] {
    sidebar_->setCollapsed(!sidebar_->isCollapsed());
  });
  auto *contextShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+J")), central);
  connect(contextShortcut, &QShortcut::activated, this, &MainWindow::toggleContextPanel);
  auto *terminalShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+`")), central);
  connect(terminalShortcut, &QShortcut::activated, this, &MainWindow::toggleTerminal);
  auto *swarmShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+A")), central);
  connect(swarmShortcut, &QShortcut::activated, this, &MainWindow::toggleSwarmPanel);
  auto *openProjectShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+O")), central);
  connect(openProjectShortcut, &QShortcut::activated, this, &MainWindow::openProject);
  auto *palette2Shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+P")), central);
  connect(palette2Shortcut, &QShortcut::activated, this, &MainWindow::showPalette);
  auto *changesShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+G")), central);
  connect(changesShortcut, &QShortcut::activated, this, &MainWindow::showEnvironmentPanel);
  auto *themeShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+T")), central);
  connect(themeShortcut, &QShortcut::activated, this, &MainWindow::toggleDarkTheme);
  auto *saveShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+S")), central);
  connect(saveShortcut, &QShortcut::activated, this, [this] {
    if (context_) static_cast<ContextPanel *>(context_)->saveActiveFile();
  });
  auto *minimizeShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+M")), central);
  connect(minimizeShortcut, &QShortcut::activated, this, [this] { showMinimized(); });
  // Ctrl+= / Ctrl+- / Ctrl+0: whole-UI zoom. Qt's global scale factor only
  // applies at startup, so the setting is saved for the next launch while the
  // text zoom gives immediate feedback in this run. Steps start from what is
  // on screen (the automatic scale when no manual zoom is chosen); Ctrl+0
  // returns to automatic.
  const auto zoomKey = [this, central](const QString &sequence, int percentStep) {
    auto *shortcut = new QShortcut(QKeySequence(sequence), central);
    connect(shortcut, &QShortcut::activated, this, [this, percentStep] {
      const int base = settings_.uiScale > 0
          ? settings_.uiScale
          : metrics::automaticUiScaleForScreen(QGuiApplication::primaryScreen());
      const int next = percentStep == 0 ? 0 : qBound(80, base + percentStep, 200);
      uiZoom_ = percentStep == 0
          ? 1.0
          : qBound(0.5, uiZoom_ * (percentStep > 0 ? 1.1 : 1.0 / 1.1), 2.0);
      applyZoom();
      const QString label = next == 0 ? QStringLiteral("UI scale automatic")
                                      : QStringLiteral("UI scale %1%").arg(next);
      if (next == settings_.uiScale) {
        toast(label);
        return;
      }
      settings_.uiScale = next;
      saveSettings();
      toast(label + QStringLiteral(" - restart LazyCode to apply"));
    });
  };
  zoomKey(QStringLiteral("Ctrl+="), 10);
  zoomKey(QStringLiteral("Ctrl++"), 10);
  zoomKey(QStringLiteral("Ctrl+-"), -10);
  zoomKey(QStringLiteral("Ctrl+0"), 0);
  // Electron treats Cmd like Ctrl (metaKey || ctrlKey): mirror with Meta twins.
  const auto metaTwin = [this, central](const QString &ctrlSequence, const QString &metaSequence, auto slot) {
    Q_UNUSED(ctrlSequence);
    auto *shortcut = new QShortcut(QKeySequence(metaSequence), central);
    connect(shortcut, &QShortcut::activated, this, [this, slot] { slot(); });
  };
  metaTwin(QStringLiteral("Ctrl+K"), QStringLiteral("Meta+K"), [this] { showPalette(); });
  metaTwin(QStringLiteral("Ctrl+Shift+P"), QStringLiteral("Meta+Shift+P"), [this] { showPalette(); });
  metaTwin(QStringLiteral("Ctrl+P"), QStringLiteral("Meta+P"), [this] { showQuickOpen(); });
  metaTwin(QStringLiteral("Ctrl+N"), QStringLiteral("Meta+N"), [this] { newTask(); });
  metaTwin(QStringLiteral("Ctrl+B"), QStringLiteral("Meta+B"), [this] { sidebar_->setCollapsed(!sidebar_->isCollapsed()); });
  metaTwin(QStringLiteral("Ctrl+,"), QStringLiteral("Meta+,"), [this] { showSettings(); });
  metaTwin(QStringLiteral("Ctrl+`"), QStringLiteral("Meta+`"), [this] { toggleTerminal(); });
  metaTwin(QStringLiteral("Ctrl+O"), QStringLiteral("Meta+O"), [this] { openProject(); });
  metaTwin(QStringLiteral("Ctrl+S"), QStringLiteral("Meta+S"), [this] {
    if (context_) static_cast<ContextPanel *>(context_)->saveActiveFile();
  });
  metaTwin(QStringLiteral("Ctrl+Shift+G"), QStringLiteral("Meta+Shift+G"), [this] { showEnvironmentPanel(); });
  metaTwin(QStringLiteral("Ctrl+Shift+T"), QStringLiteral("Meta+Shift+T"), [this] { toggleDarkTheme(); });
  metaTwin(QStringLiteral("Ctrl+Shift+A"), QStringLiteral("Meta+Shift+A"), [this] { toggleSwarmPanel(); });
  auto *ideShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+I")), central);
  connect(ideShortcut, &QShortcut::activated, this, &MainWindow::showIde);
  auto *ideMetaShortcut = new QShortcut(QKeySequence(QStringLiteral("Meta+Shift+I")), central);
  connect(ideMetaShortcut, &QShortcut::activated, this, &MainWindow::showIde);
  shellShortcuts_ = central->findChildren<QShortcut *>(QString(), Qt::FindDirectChildrenOnly);
}

void MainWindow::toggleDarkTheme()
{
  // app.js toggleTheme: flip between the light and dark charcoal themes.
  settings_.theme = ThemeManager::instance().isDark() ? QStringLiteral("charcoal-light")
                                                      : QStringLiteral("charcoal-dark");
  saveSettings();
  applySettings();
}

void MainWindow::applyZoom()
{
  setUiFontScale(uiZoom_);
  ThemeManager::instance().refresh();
}

void MainWindow::buildTaskView()
{
  taskView_ = new BackdropPage(pages_);
  auto *layout = new QHBoxLayout(taskView_);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  splitArea_ = new SplitArea(taskView_);
  splitArea_->setMainArea(true);
  layout->addWidget(splitArea_, 1);

  windows_->attachMainArea(splitArea_);
}

ChatView *MainWindow::activeChatView() const
{
  if (!registry_ || activeSessionId_.isEmpty()) return nullptr;
  return registry_->viewFor(activeSessionId_);
}

ChatView *MainWindow::ensureChatView(const QString &sessionId)
{
  if (!registry_ || sessionId.isEmpty()) return nullptr;
  if (ChatView *existing = registry_->viewFor(sessionId)) return existing;
  const Session *session = store_->find(sessionId);
  if (!session) return nullptr;
  auto *view = new ChatView(this, sessionId, taskView_);
  view->hide();
  registry_->registerView(sessionId, view);
  connect(view, &QObject::destroyed, this, [this, view] {
    skillOffers_.remove(view);
    if (registry_) registry_->unregisterView(view);
  });
  connect(view, &ChatView::skillOfferPrimaryRequested, this,
          [this, view] { handleSkillOfferPrimary(view); });
  connect(view, &ChatView::skillOfferRetireRequested, this,
          [this, view] { handleSkillOfferRetire(view); });
  connect(view, &ChatView::skillOfferDismissRequested, this,
          [this, view] { handleSkillOfferDismiss(view); });
  return view;
}

ChatView *MainWindow::owningChatView(const QString &sessionId) const
{
  if (!registry_ || sessionId.isEmpty()) return nullptr;
  if (ChatView *view = registry_->viewFor(sessionId)) return view;
  if (ChatView *view = registry_->sideViewFor(sessionId)) {
    if (view->sideSessionId() == sessionId) return view;
  }
  return nullptr;
}

void MainWindow::setSessionAttention(const QString &sessionId, bool attention)
{
  if (sessionId.isEmpty()) return;
  if (windows_) windows_->setSessionAttention(sessionId, attention);
  else if (splitArea_) splitArea_->setSessionAttention(sessionId, attention);
}

void MainWindow::setSessionTitle(const QString &sessionId, const QString &title)
{
  if (sessionId.isEmpty()) return;
  if (windows_) windows_->setSessionTitle(sessionId, title);
  if (splitArea_) splitArea_->setTabTitle(sessionId, title);
}

void MainWindow::closeViewsForSession(const QString &sessionId)
{
  if (sessionId.isEmpty()) return;
  // /btw side pane owned by a parent ChatView (possibly in a pop-out).
  if (registry_) {
    if (ChatView *owner = registry_->sideViewFor(sessionId)) {
      if (owner->sideSessionId() == sessionId) closeBtwPaneFor(owner);
    }
  }
  if (windows_) windows_->closeSessionEverywhere(sessionId);
  else if (splitArea_) splitArea_->closeTab(sessionId);
  // Views that were hidden/restored placeholders may not live in an area yet.
  if (registry_) {
    if (ChatView *view = registry_->viewFor(sessionId)) {
      registry_->unregisterView(view);
      view->deleteLater();
    }
  }
}

void MainWindow::removeSessionCascade(const QString &sessionId)
{
  if (sessionId.isEmpty()) return;
  const bool wasActive = sessionId == activeSessionId_;
  agent_->revokeBridgeSession(sessionId);
  // Closing tabs/views never cancels turns; only Stop does.
  closeViewsForSession(sessionId);
  // Remove this task's /btw side session(s) with it.
  QStringList orphanSides;
  for (const Session &candidate : store_->sessions()) {
    if (candidate.extra.value(QStringLiteral("btwParent")).toString() == sessionId)
      orphanSides.append(candidate.id);
  }
  for (const QString &sideId : orphanSides) {
    closeViewsForSession(sideId);
    agent_->revokeBridgeSession(sideId);
    store_->remove(sideId);
    queues_.remove(sideId);
    approvalQueue_.remove(sideId);
    questionQueue_.remove(sideId);
    planQueue_.remove(sideId);
    notifiedChangeCounts_.remove(sideId);
  }
  btwSessions_.remove(sessionId);
  store_->remove(sessionId);
  // Evict per-session UI state so deleted tasks cannot accumulate entries
  // for the app's lifetime.
  queues_.remove(sessionId);
  approvalQueue_.remove(sessionId);
  questionQueue_.remove(sessionId);
  planQueue_.remove(sessionId);
  notifiedChangeCounts_.remove(sessionId);
  if (wasActive) newTask();
}

void MainWindow::updatePanelsForSession(const QString &sessionId)
{
  ChatView *view = owningChatView(sessionId);
  if (!view) return;
  view->updatePanelsForSelf();
}

void MainWindow::refreshViewForSession(const QString &sessionId)
{
  ChatView *view = owningChatView(sessionId);
  if (!view) return;
  if (view == activeChatView()) {
    if (view->sideSessionId() == sessionId) refreshBtwPane();
    else refreshTask();
    return;
  }
  if (view->sideSessionId() == sessionId) {
    if (view->sidePane() && view->sidePane()->isVisible()) view->refreshBtwPane();
    else view->setDirty(true);
    return;
  }
  if (view->isVisible()) view->refreshFromStore();
  else view->setDirty(true);
}

void MainWindow::syncActiveAliases()
{
  ChatView *view = activeChatView();
  thread_ = view ? view->thread() : nullptr;
  taskComposer_ = view ? view->composer() : nullptr;
  sidePane_ = view ? view->sidePane() : nullptr;
  sideThread_ = view ? view->sideThread() : nullptr;
  sideComposer_ = view ? view->sideComposer() : nullptr;
  sideContextLabel_ = view ? view->sideContextLabel() : nullptr;
  sideSessionId_ = view ? view->sideSessionId() : QString();
  goalBar_ = view ? view->goalBar() : nullptr;
  goalPhase_ = view ? view->goalPhase_ : nullptr;
  goalObjective_ = view ? view->goalObjective_ : nullptr;
  goalToggle_ = view ? view->goalToggle_ : nullptr;
  goalPill_ = view ? view->goalPill() : nullptr;
  pinButton_ = view ? view->pinButton() : nullptr;
  todoPanel_ = view ? view->todoPanel() : nullptr;
  approvalPanel_ = view ? view->approvalPanel() : nullptr;
  questionPanel_ = view ? view->questionPanel() : nullptr;
  planPanel_ = view ? view->planPanel() : nullptr;
  queuedPanel_ = view ? view->queuedPanel() : nullptr;
  usageBar_ = view ? static_cast<UsageLimitBar *>(view->usageBar()) : nullptr;
  backgroundBar_ = view ? view->backgroundBar() : nullptr;
  backgroundLayout_ = view ? view->backgroundLayout() : nullptr;
  subagentBanner_ = view ? view->subagentBanner() : nullptr;
  subagentBannerText_ = view ? view->subagentBannerText() : nullptr;
  subagentStop_ = view ? view->subagentStop() : nullptr;
  subagentParentId_ = view ? view->subagentParentId_ : QString();
  taskTitle_ = view ? view->taskTitle() : nullptr;
  taskSub_ = view ? view->taskSub() : nullptr;
  projectChip_ = view ? view->projectChip() : nullptr;
}

void MainWindow::setActiveChatView(ChatView *view)
{
  if (!view || view->sessionId().isEmpty()) return;
  if (view->isEmbedded()) {
    activateEmbeddedChatView(view);
    return;
  }
  if (activeSessionId_ == view->sessionId()) {
    syncActiveAliases();
    return;
  }
  applyFocusedChatView(view);
}

bool MainWindow::isIdeChatSession(const QString &sessionId) const
{
  if (!store_ || sessionId.isEmpty()) return false;
  const Session *session = store_->find(sessionId);
  return session && session->extra.value(QStringLiteral("ideProjectChat")).toBool();
}

QString MainWindow::ensureIdeChatSession(const QString &workspaceRoot)
{
  if (!store_ || workspaceRoot.isEmpty() || !QFileInfo(workspaceRoot).isDir()) return {};
  QString root = QDir(workspaceRoot).canonicalPath();
  if (root.isEmpty()) root = QDir::cleanPath(QFileInfo(workspaceRoot).absoluteFilePath());
  Session *existing = nullptr;
  for (Session &candidate : store_->sessions()) {
    if (!candidate.extra.value(QStringLiteral("ideProjectChat")).toBool()) continue;
    QString candidateRoot = candidate.workspace;
    if (!candidateRoot.isEmpty() && QFileInfo(candidateRoot).isDir()) {
      const QString canonical = QDir(candidateRoot).canonicalPath();
      if (!canonical.isEmpty()) candidateRoot = canonical;
    }
    if (QDir::cleanPath(candidateRoot) != root) continue;
    if (!existing || candidate.updatedAt > existing->updatedAt) existing = &candidate;
  }
  if (existing) return existing->id;
  Session &created = store_->create(
      QStringLiteral("AI Chat · %1").arg(QFileInfo(root).fileName()), root,
      QStringLiteral("agent"), sessionModelFor(settings_));
  created.archived = true;
  created.extra[QStringLiteral("ideProjectChat")] = true;
  created.extra[QStringLiteral("ideProjectRoot")] = root;
  store_->save();
  return created.id;
}

ChatView *MainWindow::createIdeChatView(const QString &workspaceRoot, QWidget *parent)
{
  if (!registry_ || !store_ || workspaceRoot.isEmpty()) return nullptr;
  if (!QFileInfo(workspaceRoot).isDir()) return nullptr;
  const QString id = ensureIdeChatSession(workspaceRoot);
  if (id.isEmpty()) return nullptr;
  auto *view = new ChatView(this, id, parent, true);
  view->setObjectName(QStringLiteral("ideAiChatView"));
  registry_->registerView(id, view);
  connect(view, &QObject::destroyed, this, [this, view, id] {
    skillOffers_.remove(view);
    if (registry_) registry_->unregisterView(view);
    if (activeSessionId_ == id) {
      const QString restore = ideDesktopReturnSessionId_;
      activeSessionId_ = (!restore.isEmpty() && store_ && store_->find(restore)) ? restore : QString();
      syncActiveAliases();
      if (!activeSessionId_.isEmpty()) {
        if (ChatView *prev = registry_ ? registry_->viewFor(activeSessionId_) : nullptr) {
          if (!prev->isEmbedded()) refreshTask();
        }
      }
    }
  });
  connect(view, &ChatView::skillOfferPrimaryRequested, this,
          [this, view] { handleSkillOfferPrimary(view); });
  connect(view, &ChatView::skillOfferRetireRequested, this,
          [this, view] { handleSkillOfferRetire(view); });
  connect(view, &ChatView::skillOfferDismissRequested, this,
          [this, view] { handleSkillOfferDismiss(view); });
  view->refreshFromStore();
  activateEmbeddedChatView(view);
  return view;
}

void MainWindow::activateEmbeddedChatView(ChatView *view)
{
  if (!view || view->sessionId().isEmpty() || !store_) return;
  const QString id = view->sessionId();
  if (!isIdeChatSession(activeSessionId_) && !activeSessionId_.isEmpty()
      && activeSessionId_ != id) {
    ideDesktopReturnSessionId_ = activeSessionId_;
  }
  activeSessionId_ = id;
  activeSwarmId_ = SwarmManager::swarmIdFor(store_, id);
  if (agent_ && agent_->swarm()) {
    if (const Session *session = store_->find(id);
        session && !session->workspace.isEmpty())
      agent_->swarm()->restoreSwarm(session->workspace, activeSwarmId_);
  }
  if (swarmPanel_) swarmPanel_->setSwarmId(activeSwarmId_);
  if (Session *session = store_->find(id);
      session && session->extra.value(QStringLiteral("unread")).toBool()) {
    session->extra[QStringLiteral("unread")] = false;
    store_->saveSoon();
  }
  syncActiveAliases();
  updateComposerState();
  view->updatePanelsForSelf();
  view->setDirty(false);
  view->loaded_ = true;
}

void MainWindow::resetIdeChatSession(const QString &sessionId)
{
  if (!store_ || sessionId.isEmpty()) return;
  Session *old = store_->find(sessionId);
  if (!old || !old->extra.value(QStringLiteral("ideProjectChat")).toBool()) return;
  old->extra.remove(QStringLiteral("ideProjectChat"));
  old->extra[QStringLiteral("ideChatHistory")] = true;
  old->archived = true;
  store_->save();
  if (activeSessionId_ == sessionId) {
    activeSessionId_.clear();
    syncActiveAliases();
  }
  if (idePage_) idePage_->refreshAiChatPanel();
}

void MainWindow::resetIdeChatForRoot(const QString &workspaceRoot)
{
  if (!store_ || workspaceRoot.isEmpty()) return;
  QString root = QDir(workspaceRoot).canonicalPath();
  if (root.isEmpty()) root = QDir::cleanPath(workspaceRoot);
  for (Session &candidate : store_->sessions()) {
    if (!candidate.extra.value(QStringLiteral("ideProjectChat")).toBool()) continue;
    QString candidateRoot = candidate.workspace;
    if (!candidateRoot.isEmpty() && QFileInfo(candidateRoot).isDir()) {
      const QString canonical = QDir(candidateRoot).canonicalPath();
      if (!canonical.isEmpty()) candidateRoot = canonical;
    }
    if (QDir::cleanPath(candidateRoot) == root) {
      resetIdeChatSession(candidate.id);
      return;
    }
  }
  if (idePage_) idePage_->refreshAiChatPanel();
}

void MainWindow::openIdeChatPath(const QString &sessionId, const QString &path)
{
  if (path.isEmpty()) return;
  const Session *session = store_ ? store_->find(sessionId) : nullptr;
  const QString root = session && !session->workspace.isEmpty() ? session->workspace : workspace_.root();
  QString absolute = path;
  if (!QFileInfo(path).isAbsolute() && !root.isEmpty())
    absolute = QDir(root).filePath(path);
  absolute = QDir::cleanPath(absolute);
  if (!QFileInfo(absolute).isFile()) {
    toast(QStringLiteral("Could not open %1").arg(QFileInfo(path).fileName()), true);
    return;
  }
  if (!idePage_) {
    openChatPath(absolute);
    return;
  }
  showIde();
  idePage_->openPathAt(absolute, 1);
}

void MainWindow::onSessionFocused(const QString &sessionId)
{
  ChatView *view = registry_ ? registry_->viewFor(sessionId) : nullptr;
  if (!view) return;
  applyFocusedChatView(view);
}

void MainWindow::onChatSessionClosed(const QString &sessionId)
{
  if (!registry_) return;
  ChatView *view = registry_->viewFor(sessionId);
  if (view) registry_->unregisterView(view);
  if (sideSessionId_ == sessionId) sideSessionId_.clear();
  // A closed tab/window never cancels a running turn: only Stop does that.
  // Pending UI prompts for a closed view are simply not presented.
  if (activeSessionId_ == sessionId) {
    activeSessionId_.clear();
    syncActiveAliases();
  }
  if (splitArea_ && splitArea_->sessionIds().isEmpty() && pages_ && pages_->currentWidget() == taskView_)
    newTask();
}

void MainWindow::closeBtwPaneFor(ChatView *view)
{
  if (!view) return;
  if (!view->sideSessionId_.isEmpty()) registry_->unregisterSide(view->sideSessionId());
  view->sideSessionId_.clear();
  if (view->sidePane_) view->sidePane_->hide();
  if (activeChatView() == view) {
    sideSessionId_.clear();
    sidePane_ = view->sidePane_;
  }
}

void MainWindow::applyFocusedChatView(ChatView *view)
{
  if (!view) return;
  const QString id = view->sessionId();
  activeSessionId_ = id;
  activeSwarmId_ = SwarmManager::swarmIdFor(store_, id);
  if (agent_ && agent_->swarm()) {
    const Session *session = store_->find(id);
    if (session && !session->workspace.isEmpty()) agent_->swarm()->restoreSwarm(session->workspace, activeSwarmId_);
  }
  if (swarmPanel_) swarmPanel_->setSwarmId(activeSwarmId_);
  if (activitySidebar_) {
    updateActivitySidebar();
    if (activitySidebar_->hasContent()) {
      activitySidebar_->setMinimized(false, false);
      activitySidebar_->repositionOverlays();
      activitySidebar_->show();
      activitySidebar_->raise();
    } else {
      activitySidebar_->setMinimized(true, false);
      activitySidebar_->repositionOverlays();
    }
  }
  const Session *session = store_->find(id);
  if (session && !session->workspace.isEmpty() && session->workspace != workspace_.root()) {
    applyWorkspaceUi(session->workspace, false);
  }
  pages_->setCurrentWidget(taskView_);
  if (Session *mutableSession = store_->find(id);
      mutableSession && mutableSession->extra.value(QStringLiteral("unread")).toBool()) {
    mutableSession->extra[QStringLiteral("unread")] = false;
    store_->saveSoon();
  }
  if (sidebar_) sidebar_->setActiveTask(id);
  syncActiveAliases();
  refreshSidebar();
  refreshTask();
  updateComposerState();
  updateQueuedPanel();
  view->setDirty(false);
  view->loaded_ = true;
  setSessionAttention(id, false);
}

void MainWindow::rebuildUi()
{
  const QString session = activeSessionId_;
  const bool activeInMainBefore = splitArea_ && !session.isEmpty()
      && splitArea_->groupForSession(session);
  const QJsonObject mainSnapshot = windows_ ? windows_->snapshotMainArea() : QJsonObject();
  // The old main-area views are destroyed with the central widget; drop their
  // registry entries now so restored tabs create fresh ChatViews. Pop-out
  // views keep their registry entries and live windows.
  if (splitArea_ && registry_) {
    for (const QString &id : splitArea_->sessionIds()) {
      if (ChatView *view = registry_->viewFor(id)) registry_->unregisterView(view);
    }
  }
  if (QWidget *old = takeCentralWidget()) old->deleteLater();
  titleBar_ = nullptr;
  sidebar_ = nullptr;
  home_ = nullptr;
  pages_ = nullptr;
  taskView_ = nullptr;
  taskTitle_ = nullptr;
  taskSub_ = nullptr;
  projectChip_ = nullptr;
  goalPill_ = nullptr;
  pinButton_ = nullptr;
  thread_ = nullptr;
  taskComposer_ = nullptr;
  sidePane_ = nullptr;
  sideThread_ = nullptr;
  sideComposer_ = nullptr;
  sideContextLabel_ = nullptr;
  sideSessionId_.clear();
  goalBar_ = nullptr;
  goalPhase_ = nullptr;
  goalObjective_ = nullptr;
  goalToggle_ = nullptr;
  usageBar_ = nullptr;
  context_ = nullptr;
  preview_ = nullptr;
  dockerPanel_ = nullptr;
  notificationCenter_ = nullptr;
  buildUi();
  refreshSidebar();
  refreshHome();
  if (windows_ && !mainSnapshot.isEmpty()) {
    windows_->restoreMainArea(mainSnapshot, activeInMainBefore);
    if (ChatView *view = activeChatView()) {
      if (activeInMainBefore) applyFocusedChatView(view);
      else syncActiveAliases();
    }
    if (activeSessionId_.isEmpty()) newTask();
    return;
  }
  if (session.isEmpty()) newTask();
  else openSession(session);
}

void MainWindow::applySettings()
{
  // MCP servers apply live: added/changed servers connect, removed/disabled
  // servers stop and disappear without an app restart.
  if (mcp_) mcp_->setServers(settings_.mcpServers);
  BackgroundStore::instance().setFromSettings(settings_.backgroundImage, settings_.backgroundDim,
                                              settings_.backgroundFocused);
  if (home_) {
    home_->setAnimationsEnabled(settings_.animations);
    home_->setSendKey(settings_.sendKey);
  }
  setUiAnimationsEnabled(settings_.animations);
  setTimelineDetailMode(settings_.timelineDetail);
  const QString previousBase = ThemeManager::instance().theme().name;
  backdrop::setLook(settings_.backgroundBlur, settings_.backgroundDim);
  backdrop::load(settings_.customBackground);
  ThemeManager::instance().applyCustom(settings_.theme);
  applyApplicationPalette(ThemeManager::instance().theme());
  if (previousBase != ThemeManager::instance().theme().name) {
    if (!themeLoader_ && centralWidget())
      themeLoader_ = new GlisseLoaderOverlay(centralWidget());
    if (themeLoader_ && isVisible()) {
      themeLoader_->showMessage(QStringLiteral("Applying the theme"));
      QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 16);
    }
    rebuildUi();
    themeLoader_ = nullptr; // centralWidget() was replaced by rebuildUi()
    applyBackdropToUi();
    if (centralWidget()) {
      auto *done = new GlisseLoaderOverlay(centralWidget());
      done->showMessage(QStringLiteral("Applying the theme"));
      QTimer::singleShot(140, done, [done] {
        done->fadeOut(220);
        QTimer::singleShot(260, done, &QObject::deleteLater);
      });
    }
    return;
  }
  applyBackdropToUi();
  if (taskComposer_) taskComposer_->setSendKey(settings_.sendKey);
  if (home_ && home_->composer()) {
    home_->composer()->setSendKey(settings_.sendKey);
    // The permission preset may have changed on the Permissions page: the
    // home composer is not rebuilt by applySettings, so push it here.
    home_->composer()->setPermissions(settings_.permissionRead, settings_.permissionWrite,
                                      settings_.permissionCommands);
  }
  if (sidebar_) sidebar_->setWidth(settings_.sidebarWidth);
  refreshHome();
  refreshSidebar();
  refreshTask();
  refreshBtwPane();
  for (auto it = workerTranscriptViews_.begin(); it != workerTranscriptViews_.end(); ++it) {
    ThreadView *view = it.value();
    const Session *session = store_->find(it.key());
    if (!view || !session) continue;
    LiveStream live;
    bool hasLive = false;
    for (auto liveIt = live_.constBegin(); liveIt != live_.constEnd(); ++liveIt) {
      if (liveIt->sessionId == session->id) {
        live = liveIt.value();
        hasLive = true;
        break;
      }
    }
    if (hasLive) live.partsBuffer.flush(live.parts);
    view->setSession(*session, hasLive ? &live : nullptr);
  }
  if (uiAnimationsEnabled()) shimmerClock().refresh();
  refreshStatus();
}

void MainWindow::applyBackdropToUi()
{
  const bool active = backdrop::active();
  if (taskComposer_) taskComposer_->setBackdropActive(active);
  if (sideComposer_) sideComposer_->setBackdropActive(active);
  if (home_ && home_->composer()) home_->composer()->setBackdropActive(active);
  if (home_) home_->refreshBackdrop();
  if (QWidget *central = centralWidget()) {
    for (Composer *composer : central->findChildren<Composer *>())
      composer->setBackdropActive(active);
    const bool prevActive = central->property("backdropFramesApplied").toBool();
    if (prevActive != active) {
      central->setProperty("backdropFramesApplied", active);
      // Custom mode removes every panel line: frames and scroll areas become
      // frameless, splitter handles transparent via controlsQss().
      for (QFrame *frame : central->findChildren<QFrame *>()) {
        if (active) {
          if (!frame->property("backdropOrigFrameSet").toBool()) {
            frame->setProperty("backdropOrigFrame", int(frame->frameShape()));
            frame->setProperty("backdropOrigFrameSet", true);
          }
          frame->setFrameShape(QFrame::NoFrame);
        } else if (frame->property("backdropOrigFrameSet").toBool()) {
          frame->setFrameShape(QFrame::Shape(frame->property("backdropOrigFrame").toInt()));
        }
      }
    }
    central->update();
  }
  if (windows_) {
    for (ChatWindow *popout : windows_->popouts()) {
      if (!popout) continue;
      for (Composer *composer : popout->findChildren<Composer *>())
        composer->setBackdropActive(active);
      popout->update();
    }
  }
}

void MainWindow::saveSettings()
{
  settings_.save(paths::settingsFile());
}

void MainWindow::setWorkspace(const QString &root, bool persist)
{
  applyWorkspaceUi(root, persist);
}

void MainWindow::applyWorkspaceUi(const QString &root, bool persist)
{
  if (!root.isEmpty() && !QFileInfo(root).isDir()) return;
  workspace_.setRoot(root);
  if (persist && !root.isEmpty()) {
    settings_.lastWorkspace = root;
    saveSettings();
    recentProjects_.removeAll(root);
    recentProjects_.prepend(root);
    while (recentProjects_.size() > 12) recentProjects_.removeLast();
    saveProjects();
    settings_.sandboxMasks = recentProjects_;
    saveSettings();
  }
  refreshHome();
  refreshSidebar();
  refreshStatus();
  if (terminal_) static_cast<TerminalPanel *>(terminal_)->setWorkingDirectory(root);
  if (preview_) preview_->setWorkspace(root);
  if (root.isEmpty()) {
    if (context_) context_->closePanel();
  } else if (context_ && context_->isOpen()) {
    showEnvironmentPanel();
  }
}

void MainWindow::loadProjects()
{
  recentProjects_.clear();
  QFile file(paths::projectsFile());
  if (file.open(QIODevice::ReadOnly)) {
    for (const QJsonValue &value : QJsonDocument::fromJson(file.readAll()).object()
                                        .value(QStringLiteral("projects")).toArray()) {
      if (value.isString()) recentProjects_ << value.toString();
    }
  }
  if (recentProjects_.isEmpty() && !workspace_.root().isEmpty()) {
    recentProjects_ << workspace_.root();
  }
}

void MainWindow::saveProjects()
{
  QDir().mkpath(paths::userDataDir());
  const QJsonObject root{{QStringLiteral("projects"), QJsonArray::fromStringList(recentProjects_)}};
  writeJsonFile(paths::projectsFile(), root);
}

void MainWindow::showProjectSwitcher()
{
  ProjectSwitcher switcher(recentProjects_, workspace_.root(), this);
  switcher.move(mapToGlobal(QPoint((width() - switcher.width()) / 2, 80)));
  const int result = switcher.exec();
  // "Remove from workspaces" is a list edit, not a pick: apply it even when
  // the popup was then dismissed.
  const QStringList removed = switcher.removed();
  if (!removed.isEmpty()) {
    for (const QString &path : removed) recentProjects_.removeAll(path);
    saveProjects();
    settings_.sandboxMasks = recentProjects_;
    saveSettings();
    refreshSidebar();
  }
  if (result != QDialog::Accepted) return;
  if (switcher.wantsAddWorkspace()) {
    addWorkspace();
    leaveTeamModeForNavigation();
    return;
  }
  const QString chosen = switcher.chosen();
  if (!chosen.isEmpty() && chosen != workspace_.root()) setWorkspace(chosen);
  leaveTeamModeForNavigation();
}

void MainWindow::openProject()
{
  const QString root = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Open project folder"),
      workspace_.root().isEmpty() ? paths::homeDir() : workspace_.root());
  if (root.isEmpty()) return;
  setWorkspace(root);
}

// DSH "add workspace": register another folder and make it the active
// project. The navigation dialog can also create a directory, which is how a
// brand-new workspace is started.
void MainWindow::addWorkspace()
{
  const QString root = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Add workspace folder"),
      workspace_.root().isEmpty() ? paths::homeDir() : workspace_.root(),
      QFileDialog::ShowDirsOnly);
  if (root.isEmpty()) return;
  setWorkspace(root);
}

void MainWindow::openIde()
{
  showIde();
}

void MainWindow::showIde()
{
  if (!idePage_ || !pages_) return;
  if (pascalActive_) leavePascal();
  if (!isIdeChatSession(activeSessionId_)) ideDesktopReturnSessionId_ = activeSessionId_;
  if (pages_->currentWidget() != idePage_) ideReturnPage_ = pages_->currentWidget();
  ideActive_ = true;
  if (sidebar_) sidebar_->hide();
  if (titleBar_) titleBar_->hide();
  if (activitySidebar_) {
    ideRestoreActivity_ = activitySidebar_->isVisible();
    activitySidebar_->setOverlaysSuppressed(true);
    activitySidebar_->hide();
  } else {
    ideRestoreActivity_ = false;
  }
  if (context_ && context_->isVisible()) {
    ideRestoreContext_ = true;
    context_->hide();
    if (contextHandle_) contextHandle_->hide();
  } else {
    ideRestoreContext_ = false;
  }
  if (swarmPanel_ && swarmPanel_->isVisible()) {
    ideRestoreSwarm_ = true;
    swarmPanel_->hide();
  } else {
    ideRestoreSwarm_ = false;
  }
  if (preview_ && preview_->isVisible()) {
    ideRestorePreview_ = true;
    preview_->hide();
    if (previewHandle_) previewHandle_->hide();
  } else {
    ideRestorePreview_ = false;
  }
  if (terminal_ && terminal_->isVisible()) {
    ideRestoreTerminal_ = true;
    terminal_->hide();
  } else {
    ideRestoreTerminal_ = false;
  }
  for (QShortcut *shortcut : shellShortcuts_) shortcut->setEnabled(false);
  if (titleBar_) titleBar_->setIdeActive(true);
  const QString workspaceRoot = workspace_.root();
  const QString ideRoot = idePage_->projectRoot();
  if (!workspaceRoot.isEmpty() && QDir(workspaceRoot).exists()) {
    if (ideRoot.isEmpty() || QDir::cleanPath(ideRoot) != QDir::cleanPath(workspaceRoot))
      idePage_->openFolderPath(workspaceRoot);
  } else if (!ideRoot.isEmpty()) {
    idePage_->closeFolder();
  }
  updateIdeAccount();
  pages_->setCurrentWidget(idePage_);
  if (idePage_->aiChatPanelVisible()) {
    if (auto *chat = qobject_cast<ChatView *>(idePage_->aiChatWidget()))
      activateEmbeddedChatView(chat);
  }
  idePage_->focusWorkbench();
}

void MainWindow::leaveIde()
{
  if (!idePage_ || !ideActive_) return;
  const bool leavingIdeChat = isIdeChatSession(activeSessionId_);
  const QString restoreSession = ideDesktopReturnSessionId_;
  if (leavingIdeChat) {
    activeSessionId_ = (!restoreSession.isEmpty() && store_ && store_->find(restoreSession))
        ? restoreSession : QString();
    syncActiveAliases();
  }
  ideActive_ = false;
  if (pages_ && pages_->currentWidget() == idePage_) {
    QWidget *target = ideReturnPage_;
    if (!target || target == idePage_ || pages_->indexOf(target) < 0) target = home_;
    pages_->setCurrentWidget(target);
    if (target == teamPage_ && sidebar_) sidebar_->setTeamModeActive(true);
  }
  if (sidebar_) sidebar_->show();
  if (titleBar_) titleBar_->show();
  for (QShortcut *shortcut : shellShortcuts_) shortcut->setEnabled(true);
  if (titleBar_) titleBar_->setIdeActive(false);
  if (activitySidebar_) {
    activitySidebar_->setOverlaysSuppressed(false);
    if (ideRestoreActivity_ && ideReturnPage_ == taskView_) activitySidebar_->show();
  }
  if (ideRestoreContext_ && context_) {
    context_->show();
    if (contextHandle_) contextHandle_->show();
  }
  if (ideRestoreSwarm_ && swarmPanel_) swarmPanel_->show();
  if (ideRestorePreview_ && preview_) {
    preview_->show();
    if (previewHandle_) previewHandle_->show();
  }
  if (ideRestoreTerminal_ && terminal_) terminal_->show();
  if (leavingIdeChat && !activeSessionId_.isEmpty()) {
    if (ChatView *prev = registry_ ? registry_->viewFor(activeSessionId_) : nullptr) {
      if (!prev->isEmbedded()) refreshTask();
    }
  }
  if (idePage_) {
    const QString ideRoot = idePage_->projectRoot();
    if (!ideRoot.isEmpty() && QDir(ideRoot).exists()) {
      if (workspace_.root().isEmpty()
          || QDir::cleanPath(ideRoot) != QDir::cleanPath(workspace_.root())) {
        setWorkspace(ideRoot, true);
      }
    } else if (!workspace_.root().isEmpty()) {
      setWorkspace(QString(), false);
    }
    idePage_->collectWorkbenchState();
  }
}

void MainWindow::openPascal()
{
  showPascal();
}

void MainWindow::showPascal()
{
  if (!pascalPage_ || !pages_) return;
  if (pages_->currentWidget() != pascalPage_) pascalReturnPage_ = pages_->currentWidget();
  pascalActive_ = true;
  if (sidebar_) sidebar_->hide();
  if (titleBar_) titleBar_->hide();
  if (activitySidebar_) {
    pascalRestoreActivity_ = activitySidebar_->isVisible();
    activitySidebar_->hide();
    if (activitySidebar_->isMinimized()) {
      const auto orbs = findChildren<ActivitySplashOrb *>();
      for (ActivitySplashOrb *orb : orbs) orb->hide();
    }
  } else {
    pascalRestoreActivity_ = false;
  }
  if (context_ && context_->isVisible()) {
    pascalRestoreContext_ = true;
    context_->hide();
    if (contextHandle_) contextHandle_->hide();
  } else {
    pascalRestoreContext_ = false;
  }
  if (swarmPanel_ && swarmPanel_->isVisible()) {
    pascalRestoreSwarm_ = true;
    swarmPanel_->hide();
  } else {
    pascalRestoreSwarm_ = false;
  }
  if (preview_ && preview_->isVisible()) {
    pascalRestorePreview_ = true;
    preview_->hide();
    if (previewHandle_) previewHandle_->hide();
  } else {
    pascalRestorePreview_ = false;
  }
  if (terminal_ && terminal_->isVisible()) {
    pascalRestoreTerminal_ = true;
    terminal_->hide();
  } else {
    pascalRestoreTerminal_ = false;
  }
  for (QShortcut *shortcut : shellShortcuts_) shortcut->setEnabled(false);
  pages_->setCurrentWidget(pascalPage_);
  pascalPage_->focusViewport();
}

void MainWindow::leavePascal()
{
  if (!pascalPage_ || !pascalActive_) return;
  pascalActive_ = false;
  if (pages_ && pages_->currentWidget() == pascalPage_) {
    QWidget *target = pascalReturnPage_;
    if (!target || target == pascalPage_ || pages_->indexOf(target) < 0) target = home_;
    pages_->setCurrentWidget(target);
    if (target == teamPage_ && sidebar_) sidebar_->setTeamModeActive(true);
  }
  if (sidebar_) sidebar_->show();
  if (titleBar_) titleBar_->show();
  for (QShortcut *shortcut : shellShortcuts_) shortcut->setEnabled(true);
  if (activitySidebar_) {
    if (pascalRestoreActivity_ && pascalReturnPage_ == taskView_) activitySidebar_->show();
    if (activitySidebar_->isMinimized()) {
      const auto orbs = findChildren<ActivitySplashOrb *>();
      for (ActivitySplashOrb *orb : orbs) {
        if (!orb->isVisible()) {
          orb->repositionInParent();
          orb->show();
          orb->raise();
        }
      }
    }
  }
  if (pascalRestoreContext_ && context_) {
    context_->show();
    if (contextHandle_) contextHandle_->show();
  }
  if (pascalRestoreSwarm_ && swarmPanel_) swarmPanel_->show();
  if (pascalRestorePreview_ && preview_) {
    preview_->show();
    if (previewHandle_) previewHandle_->show();
  }
  if (pascalRestoreTerminal_ && terminal_) terminal_->show();
}

bool MainWindow::maybeOpenPascalForPrompt(const QString &content)
{
  if (!pascalPage_ || !store_ || content.trimmed().isEmpty()) return false;
  const lazycoder::pascal::PascalIntentResult intent = lazycoder::pascal::detectPascalIntent(content);
  if (!intent.matched) return false;
  const QString title = titleFrom(content);
  Session &session = store_->create(title, workspace_.root(), QStringLiteral("agent"), sessionModelFor(settings_));
  const QString sessionId = session.id;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  Message user;
  user.role = QStringLiteral("user");
  user.content = content;
  user.createdAt = now;
  lazycoder::appendMessageTextPart(user.parts, content);
  store_->append(sessionId, user);
  const QString summary = pascalPage_->openFromPrompt(content);
  const QString assistantText = QStringLiteral("Opened **LazyCoder Studio — 3D Architecture & Planning** for this brief.\n\n%1\n\nUse the **Back** button in Studio to return to this chat. Keep refining the plan with the AI Planner or directly in the viewport.").arg(summary);
  Message assistant;
  assistant.role = QStringLiteral("assistant");
  assistant.content = assistantText;
  assistant.createdAt = now + 1;
  lazycoder::appendMessageTextPart(assistant.parts, assistantText);
  assistant.extra[QStringLiteral("pascalStudio")] = true;
  assistant.extra[QStringLiteral("pascalTemplate")] = intent.suggestedTemplate;
  store_->append(sessionId, assistant);
  store_->save();
  openSession(sessionId);
  showPascal();
  refreshSidebar();
  return true;
}

void MainWindow::updateIdeAccount()
{
  if (!idePage_) return;
  const bool signedIn = settings_.signedIn;
  QString name = settings_.profileName.trimmed();
  if (name.isEmpty()) name = settings_.profileEmail.trimmed();
  const QString detail = signedIn
      ? (settings_.profileEmail.trimmed().isEmpty() ? QStringLiteral("Signed in to LazyCoder")
                                                    : settings_.profileEmail.trimmed())
      : QStringLiteral("Sign in with your LazyCoder website account (optional)");
  idePage_->setAccountInfo(name, detail, signedIn);
}

void MainWindow::promptWebsiteSignIn()
{
  if (settings_.signedIn) {
    updateIdeAccount();
    showSettingsTab(QStringLiteral("account"));
    return;
  }
  if (!lazycoder::promptForWebsiteToken(this, settings_)) return;
  settings_.loginSkipped = false;
  saveSettings();
  refreshProfilePhoto();
  refreshSidebar();
  updateIdeAccount();
  notifyUser(QStringLiteral("Signed in"), accountDisplayName(), QStringLiteral("success"));
}

void MainWindow::leaveTeamModeForNavigation()
{
  if (pascalActive_) leavePascal();
  if (ideActive_) leaveIde();
  if (sidebar_) sidebar_->setTeamModeActive(false);
  if (!teamPage_ || pages_->currentWidget() != teamPage_) return;
  QWidget *target = teamReturnPage_;
  if (!target || target == teamPage_) target = home_;
  pages_->setCurrentWidget(target);
}

void MainWindow::newTask()
{
  leaveTeamModeForNavigation();
  if (!navigatingHistory_) recordView(QString());
  activeSessionId_.clear();
  activeSwarmId_.clear();
  if (swarmPanel_) {
    swarmPanel_->setSwarmId(QString());
    swarmPanel_->hide();
  }
  pages_->setCurrentWidget(home_);
  if (sidebar_) sidebar_->setActiveTask(QString());
  if (activitySidebar_) activitySidebar_->hideAll();
  refreshHome();
  updateComposerState();
  home_->focusInput();
}

void MainWindow::openSession(const QString &id)
{
  const Session *session = store_->find(id);
  if (!session) return;
  leaveTeamModeForNavigation();
  if (!navigatingHistory_) recordView(id);
  // If already open in the main window, focus that tab.
  if (splitArea_ && splitArea_->groupForSession(id)) {
    splitArea_->focusSession(id);
    if (ChatView *existing = registry_ ? registry_->viewFor(id) : nullptr) {
      // Pick the view hosted in the main window's splitArea_.
      for (ChatView *candidate : registry_->viewsFor(id)) {
        if (candidate && splitArea_->isAncestorOf(candidate)) { existing = candidate; break; }
      }
      applyFocusedChatView(existing);
    }
    if (taskComposer_) taskComposer_->focusInput();
    return;
  }
  // Even if the session is currently open in a pop-out window, allow opening
  // a live synced view right here in the main window instead of forcing it to
  // live in only one place.
  ChatView *view = nullptr;
  if (registry_ && !registry_->viewsFor(id).isEmpty()) {
    view = new ChatView(this, id);
    registry_->registerView(id, view);
    connect(view, &QObject::destroyed, this, [this, view] {
      if (registry_) registry_->unregisterView(view);
    });
  } else {
    view = ensureChatView(id);
  }
  if (!view || !splitArea_) return;
  PaneGroup *preferred = splitArea_->groupForSession(activeSessionId_);
  splitArea_->openTab(id, session->title, view, preferred, true);
  applyFocusedChatView(view);
  if (taskComposer_) taskComposer_->focusInput();
}

void MainWindow::openWorkerTranscript(const QString &sessionId)
{
  if (sessionId.isEmpty()) return;
  if (QWidget *existing = workerTranscriptDialogs_.value(sessionId)) {
    existing->raise();
    existing->activateWindow();
    return;
  }
  Session *session = store_->find(sessionId);
  if (!session) return;
  auto *dialog = new QDialog(this, Qt::Window);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowTitle(QStringLiteral("Worker transcript · %1").arg(session->title));
  dialog->resize(860, 660);
  auto *layout = new QVBoxLayout(dialog);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  const QString role = session->extra.value(QStringLiteral("swarmRole")).toString();
  auto *banner = new QLabel(
      QStringLiteral("Read-only transcript · %1%2")
          .arg(role.isEmpty() ? QStringLiteral("worker") : role,
               session->extra.value(QStringLiteral("swarmLabel")).toString().isEmpty()
                   ? QString()
                   : QStringLiteral(" · ")
                         + session->extra.value(QStringLiteral("swarmLabel")).toString()),
      dialog);
  banner->setContentsMargins(14, 8, 14, 8);
  banner->setFont(uiFont(11, QFont::DemiBold));
  banner->setAutoFillBackground(!backdrop::active());
  QPalette bannerPalette = banner->palette();
  bannerPalette.setColor(QPalette::Window, backdrop::active() ? QColor(Qt::transparent)
                                                              : theme().bgSubtle);
  bannerPalette.setColor(QPalette::WindowText, theme().textSecondary);
  banner->setPalette(bannerPalette);
  layout->addWidget(banner);
  auto *view = new ThreadView(dialog);
  layout->addWidget(view, 1);

  LiveStream live;
  bool hasLive = false;
  for (auto it = live_.constBegin(); it != live_.constEnd(); ++it) {
    if (it->sessionId == sessionId) {
      live = it.value();
      hasLive = true;
      break;
    }
  }
  if (hasLive) live.partsBuffer.flush(live.parts);
  view->setSession(*session, hasLive ? &live : nullptr);
  workerTranscriptDialogs_.insert(sessionId, dialog);
  workerTranscriptViews_.insert(sessionId, view);
  connect(dialog, &QObject::destroyed, this, [this, sessionId] {
    workerTranscriptDialogs_.remove(sessionId);
    workerTranscriptViews_.remove(sessionId);
  });
  dialog->show();
}

QString MainWindow::accountDisplayName() const
{
  if (!settings_.signedIn) return QStringLiteral("Not signed in");
  if (!settings_.profileName.trimmed().isEmpty()) return settings_.profileName.trimmed();
  if (!settings_.profileEmail.trimmed().isEmpty()) return settings_.profileEmail.trimmed();
  return QStringLiteral("LazyCode account");
}

void MainWindow::refreshProfilePhoto()
{
  const QString url = settings_.signedIn ? settings_.profilePhotoUrl.trimmed() : QString();
  if (url == profilePhotoUrlLoaded_) return;
  profilePhotoUrlLoaded_ = url;
  profilePhoto_ = QPixmap();
  if (url.isEmpty()) return;

  const QString cacheFile =
      paths::userDataDir() + QStringLiteral("/profile-photo-")
      + QString::fromLatin1(
            QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha1).toHex())
      + QStringLiteral(".img");
  if (QFileInfo::exists(cacheFile) && profilePhoto_.load(cacheFile)) {
      return;
  }

  if (!modelsNam_) modelsNam_ = new QNetworkAccessManager(this);
  QNetworkRequest request{QUrl(url)};
  request.setHeader(QNetworkRequest::UserAgentHeader,
                    QStringLiteral("LazyCode profile photo"));
  QNetworkReply *reply = modelsNam_->get(request);
  connect(reply, &QNetworkReply::finished, this, [this, reply, cacheFile, url] {
    reply->deleteLater();
    if (url != settings_.profilePhotoUrl.trimmed()) return; // changed/sign-out meanwhile
    if (reply->error() != QNetworkReply::NoError) {
      logWarn(QStringLiteral("profile photo download failed: %1")
                  .arg(reply->errorString()));
      return;
    }
    const QByteArray bytes = reply->readAll();
    QPixmap photo;
    if (!photo.loadFromData(bytes)) {
      logWarn(QStringLiteral("profile photo download returned undecodable data"));
      return;
    }
    QFile file(cacheFile);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) file.write(bytes);
    profilePhoto_ = photo;
      if (sidebar_) sidebar_->setProfilePhoto(profilePhoto_);
  });
}

void MainWindow::drainEvictedSessions()
{
  if (drainingEvicted_ || !store_) return;
  const QStringList evicted = store_->takeEvictedSessionIds();
  if (evicted.isEmpty()) return;
  drainingEvicted_ = true;
  for (const QString &id : evicted) {
    // Same per-session cleanup as the Delete task-menu path.
    agent_->revokeBridgeSession(id);
    closeViewsForSession(id);
    btwSessions_.remove(id);
    // /btw side sessions of an evicted parent are orphaned with it.
    QStringList orphanSides;
    for (const Session &candidate : store_->sessions()) {
      if (candidate.extra.value(QStringLiteral("btwParent")).toString() == id) orphanSides.append(candidate.id);
    }
    for (const QString &sideId : orphanSides) {
      closeViewsForSession(sideId);
      agent_->revokeBridgeSession(sideId);
      store_->remove(sideId);
      queues_.remove(sideId);
      questionQueue_.remove(sideId);
      approvalQueue_.remove(sideId);
      planQueue_.remove(sideId);
      notifiedChangeCounts_.remove(sideId);
    }
    queues_.remove(id);
    approvalQueue_.remove(id);
    questionQueue_.remove(id);
    planQueue_.remove(id);
    notifiedChangeCounts_.remove(id);
    if (id == activeSessionId_) newTask();
  }
  drainingEvicted_ = false;
}

void MainWindow::refreshSidebar()
{
  // Coalesce the ~30 call sites into one rebuild per event-loop turn: bursts
  // of store/session events still produce a single sidebar rebuild.
  if (!sidebarRefreshTimer_) {
    sidebarRefreshTimer_ = new QTimer(this);
    sidebarRefreshTimer_->setSingleShot(true);
    sidebarRefreshTimer_->setInterval(0);
    connect(sidebarRefreshTimer_, &QTimer::timeout, this, &MainWindow::refreshSidebarNow);
  }
  if (!sidebarRefreshTimer_->isActive()) sidebarRefreshTimer_->start();
}

void MainWindow::refreshSidebarNow()
{
  drainEvictedSessions();
  refreshProfilePhoto();
  if (!sidebar_) return;
  const memory::Pressure memPressure = memory::pressure();
  if (!chatSearchActive_ || memPressure == memory::Pressure::Critical)
    sidebarSearchCache_.clear();
  const qint64 searchCacheBudget =
      memPressure == memory::Pressure::Critical ? 0 : memory::cacheBudgetBytes();
  qint64 searchCacheBytes = 0;
  for (auto it = sidebarSearchCache_.cbegin(); it != sidebarSearchCache_.cend(); ++it)
    searchCacheBytes += qint64(it->text.size()) * 2;
  QVector<TaskSummary> tasks;
  QSet<QString> seenSearchIds;
  for (Session *session : store_->ordered()) {
    // Lower-cased haystack for the sidebar chat search: the title plus recent
    // message text, bounded per chat. Cached until the chat changes so typing
    // or live-screen refreshes do not rebuild 64 KB per chat every time, with
    // the whole cache bounded by the adaptive memory budget.
    QString searchText;
    if (chatSearchActive_) {
      const QString signature = QString::number(session->updatedAt) + QLatin1Char(':')
          + QString::number(session->messages.size()) + QLatin1Char(':') + session->title;
      auto cacheIt = sidebarSearchCache_.find(session->id);
      if (cacheIt == sidebarSearchCache_.end() || cacheIt->signature != signature) {
        SidebarSearchCacheEntry entry;
        entry.signature = signature;
        QString text = session->title;
        int budget = 64 * 1024;
        for (int i = session->messages.size() - 1; i >= 0 && budget > 0; --i) {
          const QString &content = session->messages.at(i).content;
          if (content.isEmpty()) continue;
          const QString part = content.left(budget);
          text += QLatin1Char('\n') + part;
          budget -= part.size();
        }
        entry.text = text.toLower();
        if (cacheIt != sidebarSearchCache_.end()) {
          searchCacheBytes -= qint64(cacheIt->text.size()) * 2;
          sidebarSearchCache_.erase(cacheIt);
          cacheIt = sidebarSearchCache_.end();
        }
        const qint64 entryBytes = qint64(entry.text.size()) * 2;
        if (entryBytes <= searchCacheBudget - searchCacheBytes) {
          cacheIt = sidebarSearchCache_.insert(session->id, entry);
          searchCacheBytes += entryBytes;
        }
        searchText = cacheIt == sidebarSearchCache_.end() ? entry.text : cacheIt->text;
      } else {
        searchText = cacheIt->text;
      }
      seenSearchIds.insert(session->id);
    }
    QString preview;
    for (int i = session->messages.size() - 1; i >= 0; --i) {
      const Message &message = session->messages.at(i);
      if (!message.isAssistant()) continue;
      preview = message.content.simplified();
      if (preview.size() > 140) preview = preview.left(139) + QChar(0x2026);
      break;
    }
    bool failed = false;
    for (int i = session->messages.size() - 1; i >= 0; --i) {
      const Message &message = session->messages.at(i);
      if (!message.isAssistant()) continue;
      if (!message.streaming && !message.error.isEmpty()
          && message.error != QStringLiteral("Stopped"))
        failed = true;
      break;
    }
    TaskSummary summary;
    summary.id = session->id;
    summary.title = session->title;
    summary.mode = session->mode;
    summary.workspace = session->workspace;
    summary.updatedAt = session->updatedAt;
    summary.pinned = session->pinned;
    summary.running = agent_->isRunning(session->id);
    summary.needsApproval = !approvalQueue_.value(session->id).isEmpty();
    summary.needsAnswer = !questionQueue_.value(session->id).isEmpty()
        || !planQueue_.value(session->id).isEmpty();
    summary.failed = failed && !summary.running;
    summary.unread = session->extra.value(QStringLiteral("unread")).toBool();
    summary.preview = preview;
    summary.parentId = session->extra.value(QStringLiteral("subagentParent")).toString();
    summary.searchText = searchText;
    summary.teamProjectId = session->extra.value(QStringLiteral("teamProjectId")).toString();
    summary.teamRoleId = session->extra.value(QStringLiteral("teamRoleId")).toString();
    summary.projectTitle = summary.teamProjectId.isEmpty()
        ? QString()
        : teamProjectTitles_.value(summary.teamProjectId);
    tasks.append(summary);
  }
  sidebar_->setTasks(tasks);
  sidebar_->setWorkspace(workspace_.root());
  sidebar_->setActiveTask(activeSessionId_);
  sidebar_->setProfilePhoto(profilePhoto_);
  sidebar_->setProfile(accountDisplayName(),
                       settings_.signedIn ? QStringLiteral("lazycoder account")
                                          : QStringLiteral("Sign in optional"),
                       settings_.profileColor);
  updateIdeAccount();
  if (chatSearchActive_) {
    for (auto it = sidebarSearchCache_.begin(); it != sidebarSearchCache_.end();) {
      if (!seenSearchIds.contains(it.key())) it = sidebarSearchCache_.erase(it);
      else ++it;
    }
  }
}

void MainWindow::refreshHome()
{
  if (!home_) return;
  home_->setWorkspace(workspace_.root());
  const bool cli = settings_.agentEngine == QStringLiteral("cli");
  const bool externalEngine = cli || settings_.agentEngine == QStringLiteral("claude")
      || settings_.agentEngine == QStringLiteral("opencode")
      || settings_.agentEngine == QStringLiteral("antigravity");
  const QString modelName = sessionModelFor(settings_);
  const QString label = cli ? QStringLiteral("External agent CLI")
                            : (modelName.isEmpty() ? QStringLiteral("Configure a model") : modelName);
  const bool connected = externalEngine || endpointReady();
  home_->setModel(label, connected);
  if (home_->composer()) {
    home_->composer()->setSendKey(settings_.sendKey);
    home_->composer()->setMode(QStringLiteral("agent"));
    home_->composer()->setModelLabel(label, connected);
    home_->composer()->setModelOptions(QStringList{modelName} + settings_.recentModels);
  }
  pushModelData();
  updateComposerStats();
}

void MainWindow::updateSubagentBanner()
{
  updateSubagentBannerFor(activeChatView());
}

void MainWindow::updateSubagentBannerFor(ChatView *view)
{
  if (!view || !view->subagentBanner()) return;
  const Session *session = store_ ? store_->find(view->sessionId()) : nullptr;
  const QString parentId =
      session ? session->extra.value(QStringLiteral("subagentParent")).toString() : QString();
  if (parentId.isEmpty()) {
    view->subagentParentId_.clear();
    view->subagentBanner_->hide();
    return;
  }
  view->subagentParentId_ = parentId;
  const Session *parent = store_->find(parentId);
  const QString parentTitle = parent ? parent->title : parentId.left(8);
  const bool running = agent_->isRunning(session->id);
  QString status = session->extra.value(QStringLiteral("subagentStatus")).toString();
  if (running) status = QStringLiteral("Running");
  else if (status == QStringLiteral("partial")) status = QStringLiteral("Partial");
  else if (status == QStringLiteral("failed")) status = QStringLiteral("Failed");
  else if (status == QStringLiteral("cancelled") || status == QStringLiteral("interrupted")) {
    status = QStringLiteral("Cancelled");
  } else status = QStringLiteral("Finished");
  if (view->subagentBannerText_)
    view->subagentBannerText_->setText(QStringLiteral("Subagent of %1 · %2").arg(parentTitle, status));
  if (view->subagentStop_) {
    view->subagentStop_->setVisible(running);
    view->subagentStop_->setEnabled(running);
  }
  view->subagentBanner_->show();
}

void MainWindow::refreshTask()
{
  if (swarmPanel_) swarmPanel_->scheduleRefresh();
  refreshSlashSkills();
  if (!thread_ || activeSessionId_.isEmpty()) return;
  const Session *session = store_->find(activeSessionId_);
  if (!session) {
    newTask();
    return;
  }
  taskTitle_->setText(session->title);
  const QString viewRoot = session->workspace.isEmpty() ? workspace_.root() : session->workspace;
  if (splitArea_) splitArea_->setTabTitle(session->id, session->title);
  taskSub_->setText(QStringLiteral("%1 mode · %2")
                        .arg(modeLabel(session->mode),
                             viewRoot.isEmpty() ? QStringLiteral("no project")
                                                : QFileInfo(viewRoot).fileName()));
  projectChip_->setText((viewRoot.isEmpty() ? QStringLiteral("No project")
                                            : QFileInfo(viewRoot).fileName())
                        + QStringLiteral("  ▾"));
  pinButton_->setActive(session->pinned);
  updateSubagentBanner();
  updateQueuedPanel();

  LiveStream live;
  bool hasLive = false;
  for (auto it = live_.constBegin(); it != live_.constEnd(); ++it) {
    if (it->sessionId == session->id) {
      live = it.value();
      hasLive = true;
      break;
    }
  }
  if (hasLive) live.partsBuffer.flush(live.parts);
  thread_->setSession(*session, hasLive ? &live : nullptr);
  taskComposer_->setMode(session->mode);
  taskComposer_->setPermissions(settings_.permissionRead, settings_.permissionWrite,
                                settings_.permissionCommands);
  const QString taskModel = sessionModelFor(settings_);
  taskComposer_->setModelLabel(taskModel.isEmpty() ? QStringLiteral("No model") : taskModel,
                               endpointReady());
  updateGoalBar();
  updateTodoPanel();
  presentNextQuestion();
  presentNextApproval();
  presentNextPlan();
  updateUsageBar();
  updateComposerState();
  updateComposerStats(); // visible-only push: refresh the now-shown composer
  refreshStatus();
  refreshBackgroundBar();
  refreshBtwPane();
  if (ChatView *view = activeChatView()) {
    view->setDirty(false);
    view->loaded_ = true;
  }
  if (!activeSessionId_.isEmpty()) setSessionAttention(activeSessionId_, false);
}

void MainWindow::updateTodoPanel()
{
  auto *panel = static_cast<TodoPanel *>(todoPanel_);
  if (panel) {
    // Todos now live in the full-height floating right-side ActivitySidebar.
    panel->hide();
  }
  updateActivitySidebar();
}

void MainWindow::updateActivitySidebar()
{
  if (!activitySidebar_) return;
  const Session *session = activeSession();
  const WorkspaceInfo info = workspace_.info();
  activitySidebar_->setBranch(info.gitAvailable && !info.branch.isEmpty()
                                  ? info.branch
                                  : QStringLiteral("Activity"));
  activitySidebar_->setTodos(session ? session->extra.value(QStringLiteral("todos")).toArray()
                                     : QJsonArray());

  QVector<ActivityAgentItem> agents;
  if (store_ && !activeSessionId_.isEmpty()) {
    for (const Session &s : store_->sessions()) {
      if (s.extra.value(QStringLiteral("subagentParent")).toString() != activeSessionId_) continue;
      if (s.extra.contains(QStringLiteral("btwParent"))) continue;
      ActivityAgentItem item;
      item.sessionId = s.id;
      item.label = s.extra.value(QStringLiteral("subagentDescription")).toString(s.title);
      if (item.label.isEmpty()) item.label = s.title;
      item.role = s.extra.value(QStringLiteral("swarmRole")).toString(QStringLiteral("subagent"));
      const bool running = agent_ && agent_->isRunning(s.id);
      item.status = running ? QStringLiteral("running")
                            : s.extra.value(QStringLiteral("subagentStatus")).toString(QStringLiteral("completed"));
      item.action = s.extra.value(QStringLiteral("subagentCurrentTool")).toString();
      item.isSwarm = false;
      agents.append(item);
    }
  }
  if (agent_ && agent_->swarm() && !activeSwarmId_.isEmpty()) {
    const SwarmSnapshot snap = agent_->swarm()->snapshot(activeSwarmId_);
    for (const AgentSnapshot &a : snap.agents) {
      ActivityAgentItem item;
      item.sessionId = a.sessionId;
      item.label = a.label.isEmpty() ? (a.role.isEmpty() ? a.id : a.role) : a.label;
      item.role = a.role;
      switch (a.state) {
      case AgentState::Running: item.status = QStringLiteral("running"); break;
      case AgentState::Completed: item.status = QStringLiteral("completed"); break;
      case AgentState::Failed: item.status = QStringLiteral("failed"); break;
      case AgentState::Cancelled: item.status = QStringLiteral("cancelled"); break;
      default: item.status = QStringLiteral("queued"); break;
      }
      item.action = a.currentAction;
      item.isSwarm = true;
      agents.append(item);
    }
  }
  activitySidebar_->setAgents(agents);

  QVector<ActivityTerminalItem> terms;
  if (agent_ && !activeSessionId_.isEmpty()) {
    for (const BackgroundProcessInfo &info : agent_->backgroundProcesses(activeSessionId_)) {
      ActivityTerminalItem item;
      item.key = QStringLiteral("process:") + info.id;
      item.processId = info.id;
      item.title = info.command.section(QLatin1Char('\n'), 0, 0).left(48);
      item.command = info.command;
      item.output = info.tail;
      item.running = info.running;
      terms.append(item);
    }
  }
  if (auto *panel = static_cast<TerminalPanel *>(terminal_); panel && panel->hasSession()) {
    ActivityTerminalItem item;
    item.key = QStringLiteral("terminal:main");
    item.title = QStringLiteral("Terminal");
    item.command = panel->sessionCwd();
    item.running = true;
    item.isMainTerminal = true;
    terms.append(item);
  }
  activitySidebar_->setTerminals(terms);
}

void MainWindow::presentNextApproval()
{
  auto *panel = static_cast<PermissionPanel *>(approvalPanel_);
  if (!panel) return;
  QVector<PendingApprovalUi> queue = approvalQueue_.value(activeSessionId_);
  if (queue.isEmpty() && !sideSessionId_.isEmpty() && sidePane_ && sidePane_->isVisible())
    queue = approvalQueue_.value(sideSessionId_); // /btw side turn awaiting approval
  if (queue.isEmpty()) {
    panel->hide();
    presentedApprovalId_.clear();
    return;
  }
  const PendingApprovalUi &next = queue.first();
  if (next.toolCallId == presentedApprovalId_ && panel->isVisible()) return;
  presentedApprovalId_ = next.toolCallId;
  panel->present(next.toolCallId, next.kind, next.description);
}

void MainWindow::presentNextQuestion()
{
  auto *panel = static_cast<QuestionPanel *>(questionPanel_); // created by us below
  if (!panel) return;
  QVector<PendingQuestionUi> queue = questionQueue_.value(activeSessionId_);
  if (queue.isEmpty() && !sideSessionId_.isEmpty() && sidePane_ && sidePane_->isVisible())
    queue = questionQueue_.value(sideSessionId_);
  if (queue.isEmpty()) {
    panel->hide();
    presentedQuestionId_.clear();
    return;
  }
  const PendingQuestionUi &next = queue.first();
  if (next.toolCallId == presentedQuestionId_ && panel->isVisible()) return;
  presentedQuestionId_ = next.toolCallId;
  panel->present(next.toolCallId, next.questions);
}

void MainWindow::presentNextPlan()
{
  auto *panel = static_cast<PlanPanel *>(planPanel_);
  if (!panel) return;
  QVector<PendingPlanUi> queue = planQueue_.value(activeSessionId_);
  if (queue.isEmpty() && !sideSessionId_.isEmpty() && sidePane_ && sidePane_->isVisible())
    queue = planQueue_.value(sideSessionId_);
  if (queue.isEmpty()) {
    panel->hide();
    presentedPlanId_.clear();
    return;
  }
  const PendingPlanUi &next = queue.first();
  if (next.toolCallId == presentedPlanId_ && panel->isVisible()) return;
  presentedPlanId_ = next.toolCallId;
  panel->present(next.toolCallId, next.plan);
}

void MainWindow::updateGoalBar()
{
  if (!goalBar_) return;
  const Session *session = activeSession();
  if (!session || !session->hasGoal) {
    goalBar_->hide();
    if (goalPill_) goalPill_->setCheckedLook(false);
    return;
  }
  // Agent-set goals (create_goal / GOAL: marker) must surface here too:
  // the bar stays visible for the whole goal lifetime, not just after /goal.
  goalBar_->setVisible(true);
  QString phaseText = session->goal.phase.left(1).toUpper() + session->goal.phase.mid(1);
  if (session->goal.phase == QStringLiteral("active") && !agent_->goalArmed(session->id)) {
    phaseText += QStringLiteral(" · idle");
  }
  goalPhase_->setText(phaseText);
  // DEEPSEEK Harness keeps roundsStarted/maxGoalRounds model-facing (tool
  // results), not as a bare fraction in the UI; keep it as a tooltip.
  goalPhase_->setToolTip(QStringLiteral("Goal rounds used: %1 of %2")
                             .arg(session->goal.roundsStarted)
                             .arg(session->goal.maxRounds));
  goalObjective_->setText(session->goal.objective);
  goalObjective_->setToolTip(session->goal.blockedReason.isEmpty() ? session->goal.objective
                                                                    : session->goal.objective
                                                                          + QStringLiteral("\nBlocked: ")
                                                                          + session->goal.blockedReason);
  goalToggle_->setIconName(session->goal.phase == QStringLiteral("active")
                               ? QStringLiteral("pause") : QStringLiteral("play"));
  goalPill_->setCheckedLook(true);
}

void MainWindow::updateComposerState()
{
  if (registry_) {
    for (ChatView *view : registry_->views()) view->updateComposerForSelf();
  }
  const bool busy = !activeSessionId_.isEmpty() && agent_
      && (agent_->isRunning(activeSessionId_) || agent_->isCompacting(activeSessionId_));
  if (taskComposer_) taskComposer_->setBusy(busy);
  if (home_) home_->setBusy(false);
  updateBtwComposerState();
}

void MainWindow::refreshStatus()
{
  auto *strip = static_cast<StatusStrip *>(statusBar_);
  if (!strip) return;
  const WorkspaceInfo info = workspace_.root().isEmpty() ? WorkspaceInfo() : workspace_.info();

  // app.js engineDisplay.
  QString connectionLabel = QStringLiteral("Local");
  bool connected = endpointReady();
  if (settings_.agentEngine == QStringLiteral("claude")) {
    connectionLabel = QStringLiteral("Claude");
    connected = true;
  } else if (settings_.agentEngine == QStringLiteral("opencode")) {
    const bool installed = !ExternalAgent::resolveExecutable(
        ExternalAgent::OpenCode, settings_.opencodePath).isEmpty();
    connectionLabel = installed ? QStringLiteral("OpenCode") : QStringLiteral("OpenCode (not installed)");
    connected = installed || endpointReady();
  } else if (settings_.agentEngine == QStringLiteral("antigravity")) {
    connectionLabel = QStringLiteral("Antigravity");
    connected = true;
  }

  const QString workspaceName = workspace_.root().isEmpty()
      ? QStringLiteral("No project")
      : QFileInfo(workspace_.root()).fileName();
  const QString branchText = workspace_.root().isEmpty()
      ? QStringLiteral("no repository")
      : (info.gitAvailable ? (info.branch.isEmpty() ? QStringLiteral("repository") : info.branch)
                           : QStringLiteral("no git"));

  int changes = 0;
  qint64 used = -1; // unknown: the meter shows "--" instead of an estimate
  const int displayLimit = displayContextLimit();
  if (const Session *session = activeSession()) {
    for (const Change &change : session->changes) {
      if (!change.reverted) ++changes;
    }
    // Only an accurate occupancy: the engine's last per-request prompt, or a
    // stored provider prompt that fits the window. Merged cache counters read
    // 6M+ for a ~300k context and must not be displayed as if exact.
    const int exact = contextPromptTokens(session->messages, displayLimit);
    if (exact > 0) used = exact;
  }
  strip->setData(connectionLabel, connected, workspaceName, branchText, changes);
  Q_UNUSED(used);
  Q_UNUSED(displayLimit);

  const QString composerBranch =
      (!workspace_.root().isEmpty() && info.gitAvailable && !info.branch.isEmpty()) ? info.branch
                                                                                    : QString();
  if (taskComposer_) taskComposer_->setWorkspaceInfo(QStringLiteral("Local"), composerBranch);
  if (home_ && home_->composer())
    home_->composer()->setWorkspaceInfo(QStringLiteral("Local"), composerBranch);

}


namespace {

struct DetectedEditor {
  QString id;
  QString label;
  QString executable;
};

QVector<DetectedEditor> detectEditors()
{
  // main.js EDITOR_CANDIDATES.
  static const QVector<QPair<QString, QString>> candidates{
      {QStringLiteral("code"), QStringLiteral("VS Code")},
      {QStringLiteral("code-insiders"), QStringLiteral("VS Code Insiders")},
      {QStringLiteral("cursor"), QStringLiteral("Cursor")},
      {QStringLiteral("windsurf"), QStringLiteral("Windsurf")},
      {QStringLiteral("zed"), QStringLiteral("Zed")},
      {QStringLiteral("subl"), QStringLiteral("Sublime Text")},
      {QStringLiteral("idea"), QStringLiteral("IntelliJ IDEA")},
      {QStringLiteral("webstorm"), QStringLiteral("WebStorm")},
      {QStringLiteral("pycharm"), QStringLiteral("PyCharm")},
      {QStringLiteral("antigravity"), QStringLiteral("Antigravity")},
  };
  QVector<DetectedEditor> found;
  for (const auto &candidate : candidates) {
    const QString executable = QStandardPaths::findExecutable(candidate.first);
    if (!executable.isEmpty()) {
      found.append({candidate.first == QStringLiteral("subl") ? QStringLiteral("sublime") : candidate.first,
                    candidate.second, executable});
    }
  }
  return found;
}

QPixmap avatarPixmap(const QString &name, int size, const QPixmap &photo = QPixmap())
{
  const qreal dpr = [] {
    if (const QScreen *screen = QGuiApplication::primaryScreen()) return qMax<qreal>(1.0, screen->devicePixelRatio());
    return 1.0;
  }();
  const int px = qMax(1, qRound(size * dpr));
  const QRect logicalRect(0, 0, size, size);
  QPixmap pixmap(px, px);
  pixmap.setDevicePixelRatio(dpr);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  if (!photo.isNull()) {
    QPainterPath clip;
    clip.addEllipse(logicalRect);
    painter.setClipPath(clip);
    const QSize target(px, px);
    const QPixmap scaled =
        photo.scaled(target, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    const int x = (scaled.width() - target.width()) / 2;
    const int y = (scaled.height() - target.height()) / 2;
    QPixmap cropped = scaled.copy(x, y, target.width(), target.height());
    cropped.setDevicePixelRatio(dpr);
    painter.drawPixmap(0, 0, cropped);
    return pixmap;
  }
  painter.setPen(Qt::NoPen);
  painter.setBrush(theme().bgMuted);
  painter.drawEllipse(logicalRect);
  painter.setPen(theme().textSecondary);
  painter.setFont(uiFont(11, QFont::DemiBold));
  const QString initials = name.trimmed().isEmpty() ? QStringLiteral("L") : name.trimmed().left(1).toUpper();
  painter.drawText(logicalRect, Qt::AlignCenter, initials);
  return pixmap;
}

} // namespace

QString MainWindow::resolveProjectRoot(const QString &rootOrKey, QString *teamProjectId) const
{
  if (teamProjectId) teamProjectId->clear();
  if (!rootOrKey.startsWith(QStringLiteral("team:"))) return rootOrKey;
  const QString id = rootOrKey.mid(5);
  if (teamProjectId) *teamProjectId = id;
  if (teamRunner_) {
    for (const TeamProject &project : teamRunner_->projects())
      if (project.id == id) return project.folder;
  }
  for (const TeamProject &project : TeamProjectStore::load())
    if (project.id == id) return project.folder;
  return {};
}

void MainWindow::showProjectMenu(const QString &root, QWidget *anchor)
{
  if (!anchor) return;
  showProjectMenuRect(root, QRect(anchor->mapToGlobal(anchor->rect().topLeft()), anchor->size()));
}

void MainWindow::showProjectMenuAt(const QString &rootOrKey, const QPoint &topLeft)
{
  showProjectMenuRect(rootOrKey, QRect(topLeft, QSize(180, 24)));
}

// app.js openProjectMenu: host head, editor, scripts, branch/git-init, close.
// Glass version: same entries/animation as the task glass menu.
void MainWindow::showProjectMenuRect(const QString &rootOrKey, const QRect &anchorRect)
{
  QString teamProjectId;
  const QString root = resolveProjectRoot(rootOrKey, &teamProjectId);

  const std::function<void(QVector<GlassMenuItem>, QPoint, QString)> openGlass =
      [this](QVector<GlassMenuItem> items, const QPoint &pos, const QString &label) {
        if (glassProjectMenu_) glassProjectMenu_->deleteLater();
        auto *menu = new ContextMenu(this);
        glassProjectMenu_ = menu;
        connect(menu, &ContextMenu::openChanged, this, [this, menu](bool open) {
          if (!open) {
            if (glassProjectMenu_ == menu) glassProjectMenu_ = nullptr;
            menu->deleteLater();
          }
        });
        menu->setItems(items);
        menu->setMenuLabel(label);
        menu->openAt(pos);
      };
  const auto makeItem = [this](const QString &label, const QString &iconName,
                               const std::function<void()> &run) {
    GlassMenuItem item;
    item.label = label;
    if (!iconName.isEmpty()) {
      item.icon =
          QIcon(iconPixmap(iconName, 16, theme().textSecondary, devicePixelRatioF()));
    }
    item.onSelect = run;
    return item;
  };

  if (root.isEmpty()) {
    openGlass({makeItem(QStringLiteral("Open project folder…"), QStringLiteral("folder-open"),
                        [this] { openProject(); }),
               makeItem(QStringLiteral("Switch workspace…"), QStringLiteral("folder"),
                        [this] { showProjectSwitcher(); })},
              QPoint(anchorRect.left() - 8, anchorRect.bottom() + 8), QStringLiteral("Project"));
    return;
  }

  const QVector<DetectedEditor> editors = detectEditors();
  const WorkspaceInfo info = WorkspaceService(root).info();
  const bool isRepo = info.gitAvailable;
  const QJsonArray scripts = settings_.projectScripts.value(root).toArray();

  QVector<GlassMenuItem> items;

  GlassMenuItem head;
  head.isHeader = true;
  head.label = QSysInfo::machineHostName().isEmpty() ? QStringLiteral("This machine")
                                                     : QSysInfo::machineHostName();
  head.icon = QIcon(iconPixmap(QStringLiteral("monitor"), 16, theme().textSecondary,
                               devicePixelRatioF()));
  head.trailingIcon = QIcon(iconPixmap(QStringLiteral("folder"), 16, theme().textSecondary,
                                       devicePixelRatioF()));
  head.onTrailingSelect = [this, root] { QDesktopServices::openUrl(QUrl::fromLocalFile(root)); };
  items.append(head);

  if (!editors.isEmpty()) {
    GlassMenuItem editorItem;
    editorItem.label = QStringLiteral("Open in ") + editors.first().label;
    editorItem.icon =
        QIcon(iconPixmap(QStringLiteral("code"), 16, theme().textSecondary, devicePixelRatioF()));
    if (editors.size() > 1) {
      editorItem.chevron = true;
      editorItem.onSelectWithRect = [this, openGlass, editors, root](const QRect &rowRect) {
        QVector<GlassMenuItem> sub;
        for (const DetectedEditor &editor : editors) {
          GlassMenuItem subItem;
          subItem.label = editor.label;
          subItem.icon = QIcon(iconPixmap(QStringLiteral("code"), 16, theme().textSecondary,
                                          devicePixelRatioF()));
          subItem.onSelect = [exe = editor.executable, root] {
            QProcess::startDetached(exe, {root});
          };
          sub.append(subItem);
        }
        openGlass(sub, QPoint(rowRect.left(), rowRect.bottom() + 6), QStringLiteral("Open in"));
      };
    } else {
      const QString exe = editors.first().executable;
      editorItem.onSelect = [exe, root] { QProcess::startDetached(exe, {root}); };
    }
    items.append(editorItem);
  }

  items.append(makeItem(QStringLiteral("Add folder to project…"), QStringLiteral("folder-open"),
                        [this] { addWorkspace(); }));
  items.append(makeItem(QStringLiteral("Switch workspace…"), QStringLiteral("folder"),
                        [this] { showProjectSwitcher(); }));

  items.append(makeItem(QStringLiteral("Add project script"), QStringLiteral("plus"),
                        [this, root] {
                          bool okName = false;
                          const QString name = glassGetText(
                              this, QStringLiteral("Add project script"), QStringLiteral("Name"),
                              QString(), &okName);
                          if (!okName)
                            return;
                          bool okCommand = false;
                          const QString command = glassGetText(
                              this, QStringLiteral("Add project script"),
                              QStringLiteral("Command"), QString(), &okCommand);
                          if (!okCommand)
                            return;
                          if (name.trimmed().isEmpty() || command.trimmed().isEmpty()) {
                            toast(QStringLiteral("Name and command are required"), true);
                            return;
                          }
                          QJsonArray all = settings_.projectScripts.value(root).toArray();
                          all.append(QJsonObject{{QStringLiteral("name"), name.trimmed().left(60)},
                                                  {QStringLiteral("command"),
                                                   command.trimmed().left(500)}});
                          settings_.projectScripts[root] = all;
                          saveSettings();
                          toast(QStringLiteral("Project script added"));
                        }));

  for (const QJsonValue &value : scripts) {
    const QJsonObject script = value.toObject();
    const QString command = script.value(QStringLiteral("command")).toString();
    GlassMenuItem scriptItem;
    scriptItem.label = script.value(QStringLiteral("name")).toString();
    scriptItem.icon =
        QIcon(iconPixmap(QStringLiteral("terminal"), 16, theme().textSecondary, devicePixelRatioF()));
    scriptItem.shortcut =
        QFontMetrics(uiFont(12)).elidedText(command, Qt::ElideRight, 170);
    scriptItem.onSelect = [this, command, root] {
      if (terminal_ && !terminal_->isVisible())
        toggleTerminal();
      if (!terminal_) return;
      if (!root.isEmpty() && root != workspace_.root()) {
        QString quoted = root;
        quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
        static_cast<TerminalPanel *>(terminal_)->runCommand(
            QStringLiteral("cd -- '%1' && %2").arg(quoted, command));
      } else {
        static_cast<TerminalPanel *>(terminal_)->runCommand(command);
      }
    };
    items.append(scriptItem);
  }

  items.append(GlassMenuItem::separator());

  if (isRepo) {
    items.append(makeItem(info.branch.isEmpty() ? QStringLiteral("repository") : info.branch,
                          QStringLiteral("git-branch"), [this, root] { showBranchInfo(nullptr, root); }));
  } else {
    items.append(makeItem(QStringLiteral("Initialize Git"), QStringLiteral("git-branch"),
                          [this, root] {
                            QProcess process;
                            process.setProgram(QStringLiteral("git"));
                            process.setArguments({QStringLiteral("init")});
                            process.setWorkingDirectory(root);
                            process.start();
                            if (!process.waitForFinished(5000)
                                || process.exitStatus() != QProcess::NormalExit
                                || process.exitCode() != 0) {
                              toast(QStringLiteral("Git init failed: ") + process.errorString(),
                                    true);
                              return;
                            }
                            toast(QStringLiteral("Initialized Git repository"));
                            refreshStatus();
                          }));
  }

  const bool projectPinned = sidebar_ && sidebar_->isProjectPinned(rootOrKey);
  items.append(makeItem(projectPinned ? QStringLiteral("Unpin project") : QStringLiteral("Pin project"),
                        QStringLiteral("pin"), [this, rootOrKey, projectPinned] {
    if (sidebar_) sidebar_->setProjectPinned(rootOrKey, !projectPinned);
  }));
  items.append(GlassMenuItem::separator());

  items.append(makeItem(QStringLiteral("Close project"), QStringLiteral("x"),
                        [this, root, teamProjectId] {
    if (root.isEmpty()) return;
    if (root != workspace_.root()) {
      // The clicked project is not the open workspace: never close the open
      // one from another project's menu.
      if (teamProjectId.isEmpty()) {
        recentProjects_.removeAll(root);
        saveProjects();
        refreshSidebar();
      }
      return;
    }
    if (!confirmGlassAction(QStringLiteral("Close project?"),
                            QStringLiteral("Open files and conversations stay available, but "
                                           "LazyCode will no longer read this folder."),
                            QStringLiteral("Close project"), false))
      return;
    setWorkspace(QString(), false);
    if (preview_)
      preview_->hide();
    if (terminal_ && terminal_->isVisible())
      toggleTerminal();
  }));

  // Open just below-left of the anchor so the menu never covers the
  // Project row itself (glass flips upward at the bottom edge).
  openGlass(items, QPoint(anchorRect.left() - 8, anchorRect.bottom() + 8),
            QStringLiteral("Project"));
}

void MainWindow::signOutAndRestart()
{
  SecretStore::put(QStringLiteral("websiteToken"), QString(), paths::secretsFile());
  settings_.signedIn = false;
  settings_.profileName.clear();
  settings_.profileEmail.clear();
  settings_.profilePhotoUrl.clear();
  saveSettings();
  toast(QStringLiteral("Signed out - restarting to the sign-in screen"));
  const QStringList args = QCoreApplication::arguments().mid(1);
  QProcess::startDetached(QCoreApplication::applicationFilePath(), args);
  QCoreApplication::quit();
}

// app.js openProfileMenu: profile header + account items. Glass version.
void MainWindow::showProfileMenu(QWidget *anchor)
{
  if (!anchor) return;
  if (glassAccountMenu_) glassAccountMenu_->deleteLater();
  auto *menu = new ContextMenu(this);
  glassAccountMenu_ = menu;
  connect(menu, &ContextMenu::openChanged, this, [this, menu](bool open) {
    if (!open) {
      if (glassAccountMenu_ == menu) glassAccountMenu_ = nullptr;
      menu->deleteLater();
    }
  });

  const auto makeItem = [this](const QString &label, const QString &iconName,
                               const std::function<void()> &run) {
    GlassMenuItem item;
    item.label = label;
    if (!iconName.isEmpty()) {
      item.icon =
          QIcon(iconPixmap(iconName, 16, theme().textSecondary, devicePixelRatioF()));
    }
    item.onSelect = run;
    return item;
  };

  QVector<GlassMenuItem> items;
  GlassMenuItem head;
  head.isHeader = true;
  head.label = accountDisplayName();
  head.sublabel = settings_.profileEmail.isEmpty()
      ? (settings_.signedIn ? QStringLiteral("lazycoder account")
                            : QStringLiteral("Sign in optional"))
      : settings_.profileEmail;
  head.icon = QIcon(avatarPixmap(accountDisplayName(), 28, profilePhoto_));
  items.append(head);
  items.append(GlassMenuItem::separator());

  items.append(makeItem(QStringLiteral("Settings…"), QStringLiteral("settings"),
                        [this] { showSettingsTab(QStringLiteral("general")); }));
  items.append(makeItem(QStringLiteral("Usage…"), QStringLiteral("grid"),
                        [this] { showUsage(); }));
  items.append(makeItem(QStringLiteral("Model & provider"), QStringLiteral("cpu"),
                        [this] { showSettingsTab(QStringLiteral("models")); }));
  items.append(makeItem(QStringLiteral("Access permissions"), QStringLiteral("shield"),
                        [this] { showSettingsTab(QStringLiteral("permissions")); }));
  if (settings_.signedIn) {
    items.append(makeItem(QStringLiteral("Sign out"), QStringLiteral("log-out"),
                          [this] { signOutAndRestart(); }));
  } else {
    items.append(makeItem(QStringLiteral("Sign in with website…"), QStringLiteral("user"),
                          [this] {
                            if (promptForWebsiteToken(this, settings_)) {
                              settings_.loginSkipped = false;
                              saveSettings();
                              refreshProfilePhoto();
                              refreshSidebar();
                              updateIdeAccount();
                            }
                          }));
  }
  items.append(GlassMenuItem::separator());
  items.append(makeItem(QStringLiteral("About this build"), QStringLiteral("info"),
                        [this] { showSettingsTab(QStringLiteral("about")); }));

  menu->setItems(items);
  menu->setMenuLabel(QStringLiteral("Account"));
  // Glass flips upward at the bottom edge, matching the old above-anchor popup.
  menu->openAt(anchor);
}

void MainWindow::showBranchInfo(QWidget *anchorWidget, const QString &root)
{
  QWidget *anchor = anchorWidget ? anchorWidget : statusBar_;
  if (!anchor) return;
  const QString repoRoot = root.isEmpty() ? workspace_.root() : root;
  if (repoRoot.isEmpty()) {
    toast(QStringLiteral("Open a project to see repository details"));
    return;
  }
  const WorkspaceInfo info = WorkspaceService(repoRoot).info();
  const QString branch = info.gitAvailable ? info.branch : QStringLiteral("No git repository");
  showAnchoredPopup(anchor, true, false, [this, branch, info, repoRoot](QVBoxLayout *layout) {
    auto *head = new QWidget;
    auto *headLayout = new QVBoxLayout(head);
    headLayout->setContentsMargins(8, 7, 8, 8);
    headLayout->setSpacing(1);
    headLayout->addWidget(makeLabel(branch, theme().textPrimary, uiFont(13, QFont::DemiBold), head));
    auto *root = makeLabel(repoRoot, theme().textTertiary, uiFont(11), head);
    headLayout->addWidget(root);
    layout->addWidget(head);
    const QStringList files = WorkspaceService::gitStatusFiles(repoRoot);
    for (int i = 0; i < qMin(files.size(), 12); ++i) {
      auto *row = makeLabel(files[i], theme().textSecondary, uiFont(11), head);
      row->setContentsMargins(8, 2, 8, 2);
      layout->addWidget(row);
    }
    if (!backdrop::active()) {
      auto *sep = new QFrame;
      sep->setFrameShape(QFrame::HLine);
      sep->setFixedHeight(1);
      sep->setAutoFillBackground(true);
      QPalette sepPalette;
      sepPalette.setColor(QPalette::Window, theme().borderTertiary);
      sepPalette.setColor(QPalette::Base, theme().borderTertiary);
      sep->setPalette(sepPalette);
      sep->setContentsMargins(8, 4, 8, 4);
      layout->addWidget(sep);
    }
    const auto addItem = [this, layout](const QString &iconName, const QString &label, const std::function<void()> &run) {
      auto *button = new QPushButton(layout->parentWidget());
      button->setFlat(true);
      button->setCursor(Qt::PointingHandCursor);
      button->setIcon(QIcon(iconPixmap(iconName, 13, theme().textSecondary, button->devicePixelRatioF())));
      button->setText(label);
      button->setFont(uiFont(11));
      QPalette palette = button->palette();
      palette.setColor(QPalette::ButtonText, theme().textSecondary);
      button->setPalette(palette);
      button->setMinimumWidth(190);
      connect(button, &QPushButton::clicked, this, [this, run] {
        for (QObject *o = sender(); o; o = o->parent()) {
          if (auto *card = dynamic_cast<PopupCard *>(o)) { card->close(); break; }
        }
        if (run) run();
      });
      layout->addWidget(button);
    };
    addItem(QStringLiteral("diff"), QStringLiteral("Show changed files"), [this] { showEnvironmentPanel(); });
    addItem(QStringLiteral("refresh"), QStringLiteral("Refresh repository state"), [this] {
      refreshStatus();
      toast(QStringLiteral("Repository state refreshed"));
    });
  });
}

void MainWindow::showChangesPopover()
{
  QWidget *anchor = statusBar_;
  if (!anchor) return;
  Session *session = store_->find(activeSessionId_);
  if (!session || session->changes.isEmpty()) {
    toast(QStringLiteral("No file changes in this task yet"));
    return;
  }
  const QVector<Change> changes = session->changes;
  showAnchoredPopup(anchor, true, false, [this, changes](QVBoxLayout *layout) {
    auto *head = new QWidget;
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(9, 6, 9, 5);
    headLayout->setSpacing(8);
    headLayout->addWidget(makeLabel(QStringLiteral("Changed files"), theme().textPrimary,
                                    uiFont(12, QFont::DemiBold), head));
    headLayout->addStretch(1);
    auto *count = makeLabel(QString::number(changes.size()), theme().textTertiary, uiFont(11), head);
    headLayout->addWidget(count);
    layout->addWidget(head);
    for (const Change &change : changes) {
      auto *button = new QPushButton(head);
      button->setFlat(true);
      button->setCursor(Qt::PointingHandCursor);
      auto *buttonLayout = new QHBoxLayout(button);
      buttonLayout->setContentsMargins(8, 6, 8, 6);
      buttonLayout->setSpacing(7);
      auto *icon = new QLabel(button);
      icon->setPixmap(iconPixmap(QStringLiteral("file"), 12, theme().textTertiary, devicePixelRatioF()));
      buttonLayout->addWidget(icon);
      auto *copy = new QWidget(button);
      auto *copyLayout = new QVBoxLayout(copy);
      copyLayout->setContentsMargins(0, 0, 0, 0);
      copyLayout->setSpacing(0);
      copyLayout->addWidget(makeLabel(QFileInfo(change.path).fileName(), theme().textPrimary,
                                      uiFont(12, QFont::DemiBold), copy));
      const QString dir = QFileInfo(change.path).path();
      copyLayout->addWidget(makeLabel(dir == QStringLiteral(".") ? QStringLiteral(".") : dir,
                                      theme().textTertiary, uiFont(10), copy));
      buttonLayout->addWidget(copy, 1);
      buttonLayout->addWidget(makeLabel(change.reverted ? QStringLiteral("reverted") : QStringLiteral("diff"),
                                        change.reverted ? theme().textTertiary : theme().accent, uiFont(10), button));
      const QString path = change.path;
      connect(button, &QPushButton::clicked, this, [this, path] {
        for (QObject *o = sender(); o; o = o->parent()) {
          if (auto *card = dynamic_cast<PopupCard *>(o)) { card->close(); break; }
        }
        openChangePath(path);
      });
      layout->addWidget(button);
    }
  });
}

UsageSummary MainWindow::buildUsageSummary() const
{
  QVector<UsageRecord> records;
  QVector<UsageSource> sources;
  const QStringList order{QStringLiteral("lazycoder"), QStringLiteral("claude"),
                          QStringLiteral("opencode"), QStringLiteral("antigravity"),
                          QStringLiteral("codex")};
  for (const QString &kind : order) {
    records += usageStreamRecords_.value(kind);
    sources.append(usageStreamSources_.value(kind));
  }
  return usageService_->summarizeUsage(usageStreamDays_, usageStreamFrom_, usageStreamTo_,
                                       records, sources);
}

void MainWindow::requestUsageSummary(int days, bool force)
{
  UsageOverlay *overlay = usageOverlay_.data();
  if (!overlay || !usageService_) return;
  const int windowDays = UsageService::snapDays(days);
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (!force) {
    const auto cached = usageCache_.constFind(windowDays);
    if (cached != usageCache_.constEnd() && now - cached->first < 60000) {
      overlay->setLoading(false);
      overlay->setSummary(cached->second);
      return;
    }
  }

  const int generation = ++usageGeneration_;
  usageStreamDays_ = windowDays;
  usageStreamTo_ = now;
  usageStreamFrom_ = now - qint64(windowDays) * 86400000LL;
  usageStreamRecords_.clear();
  usageStreamSources_.clear();
  usageStreamPending_.clear();

  // Own usage is already in memory: paint it immediately.
  const UsageService::OwnSnapshot own = usageService_->snapshotOwn(windowDays);
  usageStreamRecords_.insert(QStringLiteral("lazycoder"), own.records);
  usageStreamSources_.insert(
      QStringLiteral("lazycoder"),
      UsageSource{QStringLiteral("lazycoder"), QStringLiteral("LazyCode"), true, own.sessions,
                  QString(), false});

  const QVector<QPair<QString, QString>> external{
      {QStringLiteral("claude"), QStringLiteral("Claude Code")},
      {QStringLiteral("opencode"), QStringLiteral("OpenCode")},
      {QStringLiteral("antigravity"), QStringLiteral("Antigravity")},
      {QStringLiteral("codex"), QStringLiteral("Codex")}};
  for (const auto &provider : external) {
    const QString &kind = provider.first;
    const QString &label = provider.second;
    const QString key = QString::number(windowDays) + QLatin1Char(':') + kind;
    const auto cached = usageProviderCache_.constFind(key);
    const bool fresh = !force && cached != usageProviderCache_.constEnd()
        && now - cached->atMs < 180000;
    if (cached != usageProviderCache_.constEnd()) {
      usageStreamRecords_.insert(kind, cached->result.records);
      UsageSource source = cached->result.source;
      source.pending = !fresh;
      usageStreamSources_.insert(kind, source);
      if (!fresh) usageStreamPending_.append(kind);
    } else {
      usageStreamSources_.insert(
          kind, UsageSource{kind, label, true, 0, QString(), true});
      usageStreamPending_.append(kind);
    }
  }

  overlay->setSummary(buildUsageSummary());
  overlay->setLoading(!usageStreamPending_.isEmpty());
  if (usageStreamPending_.isEmpty()) {
    usageCache_.insert(windowDays, {now, buildUsageSummary()});
    return;
  }

  const QStringList pending = usageStreamPending_;
  for (const QString &kind : pending) {
    auto *watcher = new QFutureWatcher<UsageProviderResult>(this);
    usageProviderWatchers_.append(watcher);
    const QString cacheKey = QString::number(windowDays) + QLatin1Char(':') + kind;
    connect(watcher, &QFutureWatcher<UsageProviderResult>::finished, this,
            [this, watcher, generation, kind, cacheKey, windowDays] {
      const UsageProviderResult result = watcher->result();
      usageProviderWatchers_.removeAll(watcher);
      watcher->deleteLater();
      // Cache even superseded scans: the next open of this range is instant.
      usageProviderCache_.insert(cacheKey,
                                 {QDateTime::currentMSecsSinceEpoch(), result});
      if (generation != usageGeneration_) return;
      usageStreamRecords_.insert(kind, result.records);
      usageStreamSources_.insert(kind, result.source);
      usageStreamPending_.removeAll(kind);
      UsageOverlay *current = usageOverlay_.data();
      if (!current) return;
      const UsageSummary partial = buildUsageSummary();
      current->setSummary(partial);
      current->setLoading(!usageStreamPending_.isEmpty());
      if (usageStreamPending_.isEmpty())
        usageCache_.insert(windowDays, {QDateTime::currentMSecsSinceEpoch(), partial});
    });
    UsageService *service = usageService_;
    const qint64 from = usageStreamFrom_;
    const qint64 to = usageStreamTo_;
    watcher->setFuture(QtConcurrent::run([service, kind, windowDays, from, to] {
      return service->collectProvider(kind, windowDays, from, to);
    }));
  }
}

void MainWindow::showUsage()
{
  if (usageOverlay_) {
    usageOverlay_->raise();
    usageOverlay_->setFocus();
    return;
  }
  if (!usageService_) usageService_ = new UsageService(store_);
  usageService_->setPricing(settings_.modelPricing);
  auto *overlay = new UsageOverlay(centralWidget());
  usageOverlay_ = overlay;
  overlay->setGeometry(centralWidget()->rect());
  connect(overlay, &UsageOverlay::rangeChanged, this, [this](int days) { requestUsageSummary(days); });
  connect(overlay, &UsageOverlay::refreshRequested, this, [this](int days) {
    const int windowDays = UsageService::snapDays(days);
    usageCache_.remove(windowDays);
    for (const QString &kind : {QStringLiteral("claude"), QStringLiteral("opencode"),
                                QStringLiteral("antigravity"), QStringLiteral("codex")})
      usageProviderCache_.remove(QString::number(windowDays) + QLatin1Char(':') + kind);
    limitCache_.clear();
    requestUsageSummary(windowDays, true);
    requestProviderLimits(true);
  });
  connect(overlay, &UsageOverlay::closed, overlay, &QObject::deleteLater);
  overlay->show();
  overlay->raise();
  overlay->setFocus();
  requestUsageSummary(1);
  requestProviderLimits(false);
}

void MainWindow::requestProviderLimits(bool force)
{
  UsageOverlay *overlay = usageOverlay_.data();
  if (!overlay) return;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  const int generation = ++limitGeneration_;
  limitPending_.clear();
  const QString claudeKey = settings_.claudeApiKey;
  const QString opencodeKey = settings_.opencodeApiKey;
  const QString agyPath = settings_.antigravityPath;

  struct Request {
    QString provider;
    QString label;
  };
  const QVector<Request> requests{
      {QStringLiteral("claude"), QStringLiteral("Claude Code")},
      {QStringLiteral("opencode"), QStringLiteral("OpenCode")},
      {QStringLiteral("antigravity"), QStringLiteral("Antigravity")},
      {QStringLiteral("codex"), QStringLiteral("Codex")}};
  for (const Request &request : requests) {
    const auto cached = limitCache_.constFind(request.provider);
    if (!force && cached != limitCache_.constEnd() && now - cached->first < 300000) {
      overlay->setLimitInfo(cached->second);
      continue;
    }
    limitPending_.append(request.provider);
    ProviderLimitInfo pending;
    pending.provider = request.provider;
    pending.label = request.label;
    pending.pending = true;
    overlay->setLimitInfo(pending);
    auto *watcher = new QFutureWatcher<ProviderLimitInfo>(this);
    limitWatchers_.append(watcher);
    const QString provider = request.provider;
    connect(watcher, &QFutureWatcher<ProviderLimitInfo>::finished, this,
            [this, watcher, generation, provider] {
      const ProviderLimitInfo result = watcher->result();
      limitWatchers_.removeAll(watcher);
      watcher->deleteLater();
      limitCache_.insert(provider, {QDateTime::currentMSecsSinceEpoch(), result});
      if (generation != limitGeneration_) return;
      limitPending_.removeAll(provider);
      UsageOverlay *current = usageOverlay_.data();
      if (!current) return;
      current->setLimitInfo(result);
      current->setLimitsPending(!limitPending_.isEmpty());
    });
    watcher->setFuture(QtConcurrent::run([provider, claudeKey, opencodeKey, agyPath] {
      if (provider == QStringLiteral("claude")) return collectClaudeLimits(claudeKey);
      if (provider == QStringLiteral("opencode")) return collectOpenCodeLimits(opencodeKey);
      if (provider == QStringLiteral("antigravity")) return collectAntigravityLimits(agyPath);
      return collectCodexLimits();
    }));
  }
  overlay->setLimitsPending(!limitPending_.isEmpty());
}

void MainWindow::checkForUpdates(bool userInitiated)
{
  if (!updater_) return;
  if (updateCheckedConn_) disconnect(updateCheckedConn_);
  updateCheckedConn_ = connect(updater_, &Updater::checked, this,
          [this, userInitiated](const UpdateManifest &manifest) {
            const qint64 firstSeen = updater_->firstSeenFor(manifest.version);
            const UpdateDecision decision = updatePolicy(
                manifest, QStringLiteral(LAZYCODER_VERSION), firstSeen,
                updater_->postponedUntil(), nowMs());
            if (!decision.available) {
              if (userInitiated) toast(QStringLiteral("LazyCode is up to date"));
              return;
            }
            // Electron hides the overlay while a normal update is postponed.
            if (decision.postponed && !userInitiated) return;
            if (QWidget *existing = findChild<QWidget *>(QStringLiteral("updateDialog"))) {
              existing->raise();
              return;
            }
            const QString product = QSysInfo::productType();
            const QString platform = product == QStringLiteral("windows")
                ? QStringLiteral("win32")
                : product == QStringLiteral("macos") ? QStringLiteral("darwin")
                                                     : QStringLiteral("linux");
            const UpdateFile file = selectUpdateFile(manifest, platform,
                                                     QSysInfo::currentCpuArchitecture(),
                                                     Updater::preferredUpdateFormat());
            const QString manifestUrl = qEnvironmentVariable("LAZYCODER_UPDATE_URL", settings_.updateUrl);
            auto *dialog = new UpdateDialog(updater_, manifest, decision, manifestUrl, file, this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->show();
            // Critical/forced and non-postponed updates download on their own.
            if (file.usable() && (decision.forced || !decision.postponed)) dialog->beginDownload();
          });
  if (updateCheckFailedConn_) disconnect(updateCheckFailedConn_);
  updateCheckFailedConn_ = connect(updater_, &Updater::checkFailed, this,
          [this, userInitiated](const QString &message) {
            if (userInitiated) toast(message, true);
          });
  updater_->check(qEnvironmentVariable("LAZYCODER_UPDATE_URL", settings_.updateUrl));
}

const Session *MainWindow::activeSession() const
{
  if (activeSessionId_.isEmpty()) return nullptr;
  return store_->find(activeSessionId_);
}

int MainWindow::contextLimitForModel(const QString &model) const
{
  const QString bare = model.section(QLatin1Char('#'), 0, 0);
  if (modelLimits_.contains(bare)) return modelLimits_.value(bare);
  const QString tail = bare.section(QLatin1Char('/'), -1);
  if (modelLimits_.contains(tail)) return modelLimits_.value(tail);
  const int hinted = contextLimitHintFromModelId(bare);
  if (hinted > 0) return hinted;
  return 0;
}

// The raw engine model id ("opencode/subq-savant-1.4-free"), the key the
// limits cache is indexed by. sessionModelFor() returns the *display* name,
// which never matches the cache and made the popover report the 150k
// fallback threshold as the model's window.
QString MainWindow::effectiveModelId() const
{
  const QString &engine = settings_.agentEngine;
  return engine == QStringLiteral("claude") ? settings_.claudeModel
      : engine == QStringLiteral("opencode") ? settings_.opencodeModel
      : engine == QStringLiteral("antigravity") ? settings_.antigravityModel
      : engine == QStringLiteral("cli") ? QString()
      : settings_.model;
}

int MainWindow::displayContextLimit() const
{
  const int resolved = contextLimitForModel(effectiveModelId());
  return resolved > 0 ? resolved : autoCompactThresholdTokens(0);
}

bool MainWindow::contextLimitResolved() const
{
  return contextLimitForModel(effectiveModelId()) > 0;
}

void MainWindow::loadModelLimitsCache()
{
  QFile file(paths::userDataDir() + QStringLiteral("/model-limits.json"));
  if (!file.open(QIODevice::ReadOnly)) return;
  const QJsonObject limits =
      QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("limits")).toObject();
  for (auto it = limits.constBegin(); it != limits.constEnd(); ++it) {
    const int value = int(it.value().toDouble());
    if (value > 0) modelLimits_.insert(it.key(), value);
  }
}

void MainWindow::saveModelLimitsCache()
{
  if (modelLimits_.isEmpty()) return;
  QJsonObject limits;
  for (auto it = modelLimits_.constBegin(); it != modelLimits_.constEnd(); ++it)
    limits[it.key()] = double(it.value());
  writeJsonFile(paths::userDataDir() + QStringLiteral("/model-limits.json"),
                QJsonObject{{QStringLiteral("limits"), limits}}, false);
}

QString MainWindow::endpointApiKey() const
{
  // The LazyCode proxy (chat.lazyconverter.space / local :8787) requires
  // the signed-in Firebase ID token, which the endpoint key field does
  // not hold — the loopback sign-in token lives in the vault instead.
  if (settings_.baseUrl.contains(QStringLiteral("chat.lazyconverter.space"))
      || settings_.baseUrl.contains(QStringLiteral("127.0.0.1:8787"))) {
    // Proxy endpoints accept only the signed-in token — never a typed
    // API key. Empty when signed out (requests then fail auth upstream).
    return SecretStore::get(QStringLiteral("websiteToken"), paths::secretsFile());
  }
  return apiKey_;
}

bool MainWindow::endpointReady() const
{
  if (!endpointApiKey().isEmpty()) return true;
  return settings_.baseUrl.contains(QStringLiteral("127.0.0.1"))
      || settings_.baseUrl.contains(QStringLiteral("localhost"));
}

ModelConfig MainWindow::modelConfig() const
{
  ModelConfig config;
  config.baseUrl = settings_.baseUrl;
  config.apiKey = endpointApiKey();
  // The turn's model is the active engine's model, not the stale endpoint
  // field: OpenCode runs opencodeModel while settings_.model may still hold
  // an old LazyCode id (which mislabelled usage as "mistral-code-latest").
  const QString activeModel = effectiveModelId().trimmed();
  config.model = activeModel.isEmpty() ? settings_.model : activeModel;
  config.providerHint = settings_.baseUrl.contains(QStringLiteral("anthropic"))
      ? QStringLiteral("anthropic") : QStringLiteral("openai");
  config.temperature = settings_.temperature;
  config.maxTokens = settings_.maxTokens;
  // Auto-compaction pressure follows the effective model's window, whichever
  // engine will actually run the turn (DSH/Kilo per-route policy).
  config.contextLimit = contextLimitForModel(effectiveModelId());
  return config;
}

bool MainWindow::ensureModelReady()
{
  if (settings_.agentEngine == QStringLiteral("cli")) {
    if (!settings_.cliEngineCommand.trimmed().isEmpty()) return true;
    toast(QStringLiteral("Configure the agent CLI command in Settings → Engines"), true);
    showSettingsTab(QStringLiteral("engines"));
    return false;
  }
  if (settings_.agentEngine == QStringLiteral("opencode")) {
    if (!ExternalAgent::resolveExecutable(ExternalAgent::OpenCode,
                                          settings_.opencodePath).isEmpty())
      return true;
    // OpenCode missing: the native local loop is the fallback when endpoint
    // credentials are configured; otherwise show the setup state clearly.
    if (endpointReady()) return true;
    toast(QStringLiteral("OpenCode is not installed. Install it with "
                         "curl -fsSL https://opencode.ai/install | bash or set its path in "
                         "Settings → Engines. The native local fallback also needs a model endpoint."),
          true);
    showSettingsTab(QStringLiteral("engines"));
    return false;
  }
  if (settings_.agentEngine == QStringLiteral("claude")
      || settings_.agentEngine == QStringLiteral("antigravity")) {
    const ExternalAgent::Kind kind = ExternalAgent::kindFromEngine(settings_.agentEngine);
    const QString path = settings_.agentEngine == QStringLiteral("claude") ? settings_.claudePath
                                                                           : settings_.antigravityPath;
    if (!ExternalAgent::resolveExecutable(kind, path).isEmpty()) return true;
    toast(QStringLiteral("%1 CLI not found. Install it or set its path in Settings → Engines.")
              .arg(ExternalAgent::label(kind)), true);
    showSettingsTab(QStringLiteral("engines"));
    return false;
  }
  if (endpointReady()) return true;
  toast(QStringLiteral("Connect a model endpoint in Settings → Models"), false);
  showSettings();
  return false;
}

void MainWindow::submitFromHome(const QString &content, const QString &mode, const QJsonArray &attachments)
{
  if (content.trimmed().isEmpty() && attachments.isEmpty()) return;
  if (maybeOpenPascalForPrompt(content)) return;
  if (!ensureModelReady()) return;
  if (workspace_.root().isEmpty() || !QFileInfo(workspace_.root()).isDir()) {
    openProject();
    if (workspace_.root().isEmpty() || !QFileInfo(workspace_.root()).isDir()) {
      toast(QStringLiteral("Open a project folder first"), false);
      return;
    }
  }
  const QString id = store_->create(titleFrom(content), workspace_.root(), mode, sessionModelFor(settings_)).id;
  openSession(id);
  startTurn(id, content, mode, attachments);
}

void MainWindow::submitForSession(const QString &sessionId, const QString &content,
                                  const QString &mode, const QJsonArray &attachments,
                                  bool allowDesktopShortcuts)
{
  if (sessionId.isEmpty() || !agent_ || !store_->find(sessionId)) return;
  if (content.trimmed().isEmpty() && attachments.isEmpty()) return;
  if (allowDesktopShortcuts && maybeOpenPascalForPrompt(content)) return;
  if (allowDesktopShortcuts && attachments.isEmpty() && isMakeSkillRequest(content)) {
    makeSkillFromChat();
    return;
  }

  // Built-in IDE AI chat: when in manual permission mode (no full access),
  // if the workspace has active problems and the user has NOT mentioned fixing
  // problems in this prompt, earlier in this chat, or in any previous chat for
  // this workspace, attach the problems list so the agent informs and asks the
  // user before making changes.
  QString effectiveContent = content;
  const bool manualMode = !(settings_.permissionWrite && settings_.permissionCommands);
  if (manualMode && isIdeChatSession(sessionId) && idePage_) {
    const QString summary = idePage_->currentProblemsSummary();
    if (!summary.isEmpty()) {
      auto mentionsProblems = [](const QString &text) -> bool {
        static const QRegularExpression re(
            QStringLiteral("\\b(fix(?:ing|ed)?\\s+(?:the\\s+)?(?:problems?|errors?|warnings?|issues?|bugs?)|"
                           "problems?\\s+panel|syntax\\s+errors?|compil(?:e|er)\\s+errors?|"
                           "build\\s+errors?|diagnostics?|linter\\s+errors?|workspace\\s+problems?)\\b"),
            QRegularExpression::CaseInsensitiveOption);
        return re.match(text).hasMatch();
      };
      bool alreadyMentioned = mentionsProblems(content);
      if (!alreadyMentioned) {
        const Session *currentSession = store_->find(sessionId);
        const QString wsClean = currentSession ? QDir::cleanPath(currentSession->workspace) : QString();
        for (const Session &s : store_->sessions()) {
          if (s.id != sessionId && (wsClean.isEmpty() || QDir::cleanPath(s.workspace) != wsClean))
            continue;
          for (const Message &m : s.messages) {
            if (m.isUser() && mentionsProblems(m.content)) {
              alreadyMentioned = true;
              break;
            }
          }
          if (alreadyMentioned) break;
        }
      }
      if (!alreadyMentioned) {
        effectiveContent += QStringLiteral(
            "\n\n[Workspace Problems Check — Manual Mode]\n"
            "The user is in manual permission mode (not full access) and has not asked to fix "
            "workspace problems yet. Answer their request above first, then briefly list these "
            "detected problems and ask if they would like you to fix them:\n\n")
            + summary;
      }
    }
  }

  if (agent_->isRunning(sessionId) || agent_->isCompacting(sessionId)) {
    queues_[sessionId].append(Queued{effectiveContent, mode, attachments});
    updateQueuedPanelForSession(sessionId);
    return;
  }
  if (const auto queued = queues_.constFind(sessionId);
      queued != queues_.constEnd() && !queued.value().isEmpty()) {
    // A follow-up is already waiting (e.g. stranded by a failed turn):
    // enqueue behind it instead of overtaking straight into startTurn.
    queues_[sessionId].append(Queued{effectiveContent, mode, attachments});
    flushQueue(sessionId);
    return;
  }
  startTurn(sessionId, effectiveContent, mode, attachments);
}

void MainWindow::submitFromTask(const QString &content, const QString &mode, const QJsonArray &attachments)
{
  if (activeSessionId_.isEmpty()) return;
  submitForSession(activeSessionId_, content, mode, attachments, true);
}

void MainWindow::startTurn(const QString &sessionId, const QString &content, const QString &mode,
                           const QJsonArray &attachments, bool retry)
{
  if (!ensureModelReady()) return;
  // No turn for this session is running here (callers guard on isRunning),
  // so any live entry left for it is an orphan from a dropped request -
  // finalize it instead of letting a second "Working for" panel stack up.
  dropLiveForSession(sessionId, QStringLiteral("Stopped"));
  if (Session *session = store_->find(sessionId);
      session && session->extra.value(QStringLiteral("unread")).toBool()) {
    session->extra[QStringLiteral("unread")] = false;
    store_->saveSoon();
  }
  const QString requestId = uuid();
  LiveStream live;
  live.sessionId = sessionId;
  live.requestId = requestId;
  live.startedAt = nowMs();
  live.running = true;
  live_[requestId] = live;
  requestSession_[requestId] = sessionId;

  AgentLoop::Request request;
  request.sessionId = sessionId;
  request.requestId = requestId;
  request.content = content;
  request.mode = mode;
  request.attachments = attachments;
  request.model = modelConfig();
  request.isRetry = retry;
  if (!agent_->start(request)) {
    live_.remove(requestId);
    requestSession_.remove(requestId);
    toast(QStringLiteral("Could not start this task"), true);
    return;
  }
  // A fresh turn supersedes any pending limit recovery for this session.
  if (usageRecovery_.remove(sessionId) > 0) {
    updateUsageBar();
    updatePanelsForSession(sessionId);
  }
  updateComposerState();
}

void MainWindow::stopActive()
{
  if (activeSessionId_.isEmpty()) return;
  agent_->cancelSession(activeSessionId_);
  toast(QStringLiteral("Stopping…"), false);
}

void MainWindow::compressContextFor(const QString &sessionId)
{
  if (sessionId.isEmpty() || !agent_) return;
  if (agent_->isRunning(sessionId)) {
    toast(QStringLiteral("Stop the running response before compacting this task."), true);
    return;
  }
  agent_->compactSession(sessionId, modelConfig(), false);
}

void MainWindow::retrySession(const QString &sessionId)
{
  if (sessionId.isEmpty() || !agent_ || agent_->isRunning(sessionId)) return;
  Session *session = store_->find(sessionId);
  if (!session) return;
  for (const QString &field : {QStringLiteral("claudeSessionId"), QStringLiteral("opencodeSessionId"),
                               QStringLiteral("antigravitySessionId"), QStringLiteral("opencodeAcpSessionId"),
                               QStringLiteral("antigravityAcpSessionId")}) {
    session->extra.remove(field);
  }
  store_->save();
  startTurn(sessionId, QString(), session->mode.isEmpty() ? QStringLiteral("agent") : session->mode,
            QJsonArray(), true);
}

void MainWindow::retryActive()
{
  retrySession(activeSessionId_);
}

// ------------------------------------------------------------- /btw side pane
ThreadView *MainWindow::viewForSession(const QString &sessionId)
{
  const QList<ThreadView *> all = viewsForSession(sessionId);
  return all.isEmpty() ? nullptr : all.first();
}

QList<ThreadView *> MainWindow::viewsForSession(const QString &sessionId)
{
  QList<ThreadView *> out;
  if (!sessionId.isEmpty() && registry_) {
    for (ChatView *view : registry_->viewsFor(sessionId)) {
      if (!view) continue;
      if (view->isVisible()) out.append(view->thread());
      else view->setDirty(true);
    }
    if (ChatView *owner = registry_->sideViewFor(sessionId)) {
      if (owner->sideSessionId() == sessionId) {
        if (owner->sidePane() && owner->sidePane()->isVisible()) out.append(owner->sideThread());
        else owner->setDirty(true);
      }
    }
  }
  if (ThreadView *worker = workerTranscriptViews_.value(sessionId); worker && worker->isVisible()) {
    if (!out.contains(worker)) out.append(worker);
  }
  return out;
}

QString MainWindow::btwContextFor(const Session &parent) const
{
  // The streaming tail is not persisted until tool/finalize boundaries, so
  // include the live partial answer when the parent turn is running.
  QString liveTail;
  for (auto it = live_.constBegin(); it != live_.constEnd(); ++it) {
    if (it.value().sessionId == parent.id && !it.value().content.trimmed().isEmpty())
      liveTail = it.value().content;
  }
  return btwContextSnapshot(parent.messages, liveTail);
}

void MainWindow::openBtwPane(const QString &parentSessionId, const QString &firstQuestion)
{
  ChatView *view = activeChatView();
  if (!view) view = ensureChatView(parentSessionId);
  openBtwPaneFor(view, parentSessionId, firstQuestion);
}

void MainWindow::openBtwPaneFor(ChatView *view, const QString &parentSessionId,
                                const QString &firstQuestion)
{
  Session *parent = store_->find(parentSessionId);
  if (!parent || !view || !view->sidePane()) return;
  if (activeChatView() != view) applyFocusedChatView(view);

  QString sideId = btwSessions_.value(parentSessionId);
  Session *side = sideId.isEmpty() ? nullptr : store_->find(sideId);
  if (!side) {
    // Reuse a persisted side session for this parent (survives restarts).
    for (Session &candidate : store_->sessions()) {
      if (candidate.extra.value(QStringLiteral("btwParent")).toString() == parentSessionId) {
        side = &candidate;
        sideId = candidate.id;
        break;
      }
    }
  }
  if (!side) {
    Session &created =
        store_->create(QStringLiteral("Side question"), parent->workspace, QStringLiteral("ask"),
                       sessionModelFor(settings_));
    created.archived = true; // hidden from the sidebar; lives in the split pane
    created.extra[QStringLiteral("btwParent")] = parentSessionId;
    side = &created;
    sideId = created.id;
    store_->save();
  }
  btwSessions_[parentSessionId] = sideId;
  if (!view->sideSessionId_.isEmpty()) registry_->unregisterSide(view->sideSessionId_);
  view->sideSessionId_ = sideId;
  registry_->registerSide(sideId, view);
  sideSessionId_ = sideId;
  // Fresh parent snapshot on every open: side answers see current work.
  side->extra[QStringLiteral("btwContext")] = btwContextFor(*parent);
  store_->saveSoon();

  if (view->sideContextLabel()) {
    view->sideContextLabel()->setText(QStringLiteral("Context from · ")
                                      + (parent->title.isEmpty() ? QStringLiteral("Untitled task") : parent->title));
  }
  auto *splitter = qobject_cast<QSplitter *>(view->sidePane()->parentWidget());
  const bool wasVisible = view->sidePane()->isVisible();
  view->sidePane()->show();
  if (splitter && !wasVisible && splitter->width() > 0) {
    const int total = splitter->width();
    const int sideW = qBound(320, total / 3, 520);
    splitter->setSizes({qMax(280, total - sideW), sideW});
  }
  if (view->sideComposer()) {
    view->sideComposer()->setMode(QStringLiteral("ask"));
    const QString model = sessionModelFor(settings_);
    view->sideComposer()->setModelLabel(model.isEmpty() ? QStringLiteral("No model") : model,
                                        endpointReady());
  }
  view->refreshBtwPane();
  view->updateBtwComposerState();
  if (!firstQuestion.trimmed().isEmpty()) {
    submitBtw(firstQuestion, QJsonArray());
  } else if (view->sideComposer()) {
    view->sideComposer()->focusInput();
  }
}

void MainWindow::closeBtwPane()
{
  closeBtwPaneFor(activeChatView());
}

void MainWindow::submitBtw(const QString &content, const QJsonArray &attachments)
{
  ChatView *view = activeChatView();
  const QString sideId = view ? view->sideSessionId() : sideSessionId_;
  if (sideId.isEmpty() || (content.trimmed().isEmpty() && attachments.isEmpty())) return;
  if (agent_->isRunning(sideId) || agent_->isCompacting(sideId)) {
    queues_[sideId].append(Queued{content, QStringLiteral("ask"), attachments});
    updateQueuedPanelForSession(sideId);
    toast(QStringLiteral("Side question queued - it is sent when the answer finishes"), false);
    return;
  }
  startTurn(sideId, content, QStringLiteral("ask"), attachments);
}

void MainWindow::refreshBtwPane()
{
  if (ChatView *view = activeChatView()) view->refreshBtwPane();
}

void MainWindow::updateBtwComposerState()
{
  if (ChatView *view = activeChatView()) view->updateBtwComposerState();
}

void MainWindow::flushQueue(const QString &sessionId)
{
  auto it = queues_.find(sessionId);
  if (it == queues_.end() || it->isEmpty()) {
    updateQueuedPanelForSession(sessionId);
    return;
  }
  if (agent_->isRunning(sessionId) || agent_->isCompacting(sessionId)) {
    updateQueuedPanelForSession(sessionId);
    return;
  }
  const Queued next = it->first();
  it->removeFirst();
  if (it->isEmpty()) queues_.erase(it);
  updateQueuedPanelForSession(sessionId);
  startTurn(sessionId, next.content, next.mode, next.attachments);
}

void MainWindow::updateQueuedPanelForSession(const QString &sessionId)
{
  if (sessionId.isEmpty()) return;
  if (ChatView *view = owningChatView(sessionId)) {
    if (view->sideSessionId() == sessionId) view->updateBtwComposerState();
    else view->updateQueuedPanelForSelf();
  }
  if (sessionId == activeSessionId_) updateQueuedPanel();
}

void MainWindow::updateQueuedPanel()
{
  auto *panel = static_cast<QueuedMessagesPanel *>(queuedPanel_);
  if (!panel) return;
  if (activeSessionId_.isEmpty()) {
    panel->setEntries({});
    return;
  }
  const QVector<Queued> items = queues_.value(activeSessionId_);
  QVector<QueuedMessagesPanel::Entry> entries;
  entries.reserve(items.size());
  for (const Queued &q : items) {
    entries.append(QueuedMessagesPanel::Entry{q.content, q.attachments});
  }
  const QString subtitle = agent_->isCompacting(activeSessionId_)
      ? QStringLiteral("Waiting for compaction to finish")
      : QStringLiteral("Sends after agent finishes working");
  panel->setEntries(entries, subtitle);
}

void MainWindow::sendQueuedNow(int index)
{
  sendQueuedNowFor(activeSessionId_, index);
}

void MainWindow::editQueued(int index)
{
  editQueuedFor(activeSessionId_, index);
}

void MainWindow::deleteQueued(int index)
{
  deleteQueuedFor(activeSessionId_, index);
}

void MainWindow::sendQueuedNowFor(const QString &sessionId, int index)
{
  if (sessionId.isEmpty()) return;
  auto it = queues_.find(sessionId);
  if (it == queues_.end() || index < 0 || index >= it->size()) return;
  const Queued item = it->takeAt(index);
  if (it->isEmpty()) queues_.erase(it);
  if (agent_->isRunning(sessionId)) {
    if (agent_->steer(sessionId, item.content, item.attachments)) {
      toast(QStringLiteral("Steering sent — picked up at the next step"), false);
      updateQueuedPanelForSession(sessionId);
      return;
    }
    // External one-shot engine: place at front and cancel current turn so
    // flushQueue immediately sends it next.
    queues_[sessionId].prepend(item);
    updateQueuedPanelForSession(sessionId);
    agent_->cancelSession(sessionId);
    return;
  }
  updateQueuedPanelForSession(sessionId);
  startTurn(sessionId, item.content, item.mode, item.attachments);
}

void MainWindow::editQueuedFor(const QString &sessionId, int index)
{
  if (sessionId.isEmpty()) return;
  ChatView *view = owningChatView(sessionId);
  Composer *composer = nullptr;
  if (view) {
    composer = view->sideSessionId() == sessionId ? view->sideComposer() : view->composer();
  }
  if (!composer) return;
  auto it = queues_.find(sessionId);
  if (it == queues_.end() || index < 0 || index >= it->size()) return;
  const Queued item = it->takeAt(index);
  if (it->isEmpty()) queues_.erase(it);
  composer->setText(item.content);
  composer->setAttachments(item.attachments);
  composer->focusInput();
  updateQueuedPanelForSession(sessionId);
}

void MainWindow::deleteQueuedFor(const QString &sessionId, int index)
{
  if (sessionId.isEmpty()) return;
  auto it = queues_.find(sessionId);
  if (it == queues_.end() || index < 0 || index >= it->size()) return;
  it->removeAt(index);
  if (it->isEmpty()) queues_.erase(it);
  updateQueuedPanelForSession(sessionId);
}

// ------------------------------------------------------------- agent events
Composer *MainWindow::modelComposer() const { return home_ ? home_->composer() : nullptr; }

void MainWindow::pushModelData()
{
  const auto push = [this](Composer *composer) {
    if (!composer) return;
    composer->setEngineState(settings_.agentEngine, settings_.model, settings_.recentModels,
                             settings_.claudeModel, settings_.opencodeModel, settings_.antigravityModel,
                             !settings_.claudeApiKey.isEmpty(), settings_.reasoningEffort);
    composer->setFavourites(settings_.favoriteModels);
  };
  if (home_) push(home_->composer());
  if (registry_) {
    for (ChatView *view : registry_->views()) {
      push(view->composer());
      push(view->sideComposer());
      view->updateComposerForSelf();
    }
  } else {
    push(taskComposer_);
    push(sideComposer_);
  }
}

void MainWindow::resetComposerTotalsCache()
{
  composerTotalsCache_.reset();
}

// app.js composerStats + updateLiveStats aggregation.
void MainWindow::updateComposerStats()
{
  ComposerStats stats;
  const int contextLimit = displayContextLimit();
  stats.contextLimit = contextLimit;
  const Session *session = activeSessionId_.isEmpty() ? nullptr : store_->find(activeSessionId_);
  const LiveStream *live = nullptr;
  for (auto it = live_.constBegin(); it != live_.constEnd(); ++it) {
    if (it->sessionId == activeSessionId_) {
      live = &it.value();
      break;
    }
  }
  const qint64 now = nowMs();

  if (session) {
    if (!composerTotalsCache_) composerTotalsCache_ = std::make_unique<ComposerTotalsCache>();
    ComposerTotalsCache &cache = *composerTotalsCache_;
    const QVector<Message> &messages = session->messages;
    const QString liveMessageId = live ? live->messageId : QString();
    bool liveStubLast = false;
    int finishedCount = int(messages.size());
    if (live && !liveMessageId.isEmpty() && !messages.isEmpty()
        && messages.last().id == liveMessageId) {
      liveStubLast = true;
      finishedCount = int(messages.size()) - 1;
    }
    const QString firstId = finishedCount > 0 ? messages.first().id : QString();
    const QString lastCoveredId = finishedCount > 0 ? messages.at(finishedCount - 1).id : QString();
    bool canExtend = cache.valid && cache.sessionId == session->id
        && cache.finishedCount <= finishedCount && cache.firstId == firstId
        && (cache.finishedCount == 0
            || (cache.finishedCount <= messages.size()
                && messages.at(cache.finishedCount - 1).id == cache.lastCoveredId));
    if (canExtend && cache.finishedCount == finishedCount && !live
        && cache.lastUpdatedAt != session->updatedAt) {
      canExtend = false; // in-place edit of a finished message while idle
    }
    if (!canExtend) {
      resetComposerTotals(cache);
      cache.valid = true;
      cache.sessionId = session->id;
      cache.firstId = firstId;
      cache.finishedCount = 0;
      cache.lastCoveredId = QString();
    }
    if (cache.finishedCount < finishedCount) {
      for (int i = cache.finishedCount; i < finishedCount; ++i)
        accumulateComposerMessage(cache, messages.at(i), settings_);
      cache.finishedCount = finishedCount;
      cache.lastCoveredId = lastCoveredId;
      cache.baseContextEstimate = estimateContextTokensUpTo(messages, finishedCount, contextLimit);
      cache.baseContextLimit = contextLimit;
    } else if (cache.baseContextLimit != contextLimit) {
      cache.baseContextEstimate = estimateContextTokensUpTo(messages, finishedCount, contextLimit);
      cache.baseContextLimit = contextLimit;
    }
    cache.valid = true;
    cache.firstId = firstId;
    if (!live || !liveStubLast) cache.lastUpdatedAt = session->updatedAt;

    QJsonObject sessionUsage = cache.sessionUsage;
    qint64 sessionTokens = cache.sessionTokens;
    QVector<ComposerModelUsage> modelAggs = cache.models;
    stats.hasSessionCost = cache.hasSessionCost;
    stats.sessionCost = cache.sessionCost;
    stats.hasInputCost = cache.hasInputCost;
    stats.inputCost = cache.inputCost;
    stats.hasOutputCost = cache.hasOutputCost;
    stats.outputCost = cache.outputCost;
    if (cache.hasLastAssistant) {
      stats.lastUsage = cache.lastUsage;
      stats.timing = cache.lastTiming;
      stats.hasLastTurnCost = cache.lastCostKnown;
      stats.lastTurnCost = cache.lastCostKnown ? cache.lastCost : 0.0;
    }
    stats.tokensPerSecond = cache.decodeMsTotal > 0
        ? double(qRound((double(cache.decodeTokens) / (double(cache.decodeMsTotal) / 1000.0)) * 10.0) / 10.0)
        : cache.lastTiming.value(QStringLiteral("tokensPerSecond")).toDouble();

    if (live) {
      QString liveModel = live->model.trimmed();
      if (liveModel.isEmpty() && liveStubLast && !messages.isEmpty())
        liveModel = messages.last().extra.value(QStringLiteral("model")).toString().trimmed();
      if (liveModel.isEmpty()) liveModel = sessionModelFor(settings_);

      const qint64 baseContext = cache.baseContextEstimate;
      const qint64 estOutput = qint64(std::llround(double(liveOutputCharCount(*live)) / 4.0));
      const bool hasReal = !live->realUsage.isEmpty();
      QJsonObject liveUsage;
      qint64 liveOutputTokens = 0;
      qint64 liveContextExact = 0;
      bool estimated = false;
      if (hasReal) {
        liveUsage = live->realUsage;
        liveOutputTokens = qint64(liveUsage.value(QStringLiteral("outputTokens")).toDouble());
        liveContextExact = live->contextTokens;
        if (liveContextExact <= 0) liveContextExact = promptTokensOf(liveUsage);
      } else {
        estimated = true;
        liveOutputTokens = estOutput;
        const qint64 inputEst = baseContext;
        liveUsage = QJsonObject{{QStringLiteral("inputTokens"), double(inputEst)},
                                {QStringLiteral("outputTokens"), double(estOutput)},
                                {QStringLiteral("totalTokens"), double(inputEst + estOutput)}};
        stats.inputEstimated = true;
        stats.outputEstimated = true;
        stats.contextEstimated = true;
      }

      sessionTokens += qint64(liveUsage.value(QStringLiteral("totalTokens")).toDouble());
      for (const char *key : {"inputTokens", "cacheReadTokens", "cacheWriteTokens", "outputTokens",
                              "reasoningTokens", "totalTokens"}) {
        sessionUsage[QLatin1String(key)] =
            sessionUsage.value(QLatin1String(key)).toDouble()
            + liveUsage.value(QLatin1String(key)).toDouble();
      }
      const CostBreakdown liveCost =
          computeUsageCost(liveUsage, settings_.modelPricing, liveModel);
      if (liveCost.known) {
        stats.hasSessionCost = true;
        stats.sessionCost += liveCost.total;
      }
      if (liveCost.hasInputCost) {
        stats.hasInputCost = true;
        stats.inputCost += liveCost.inputCost;
      }
      if (liveCost.hasOutputCost) {
        stats.hasOutputCost = true;
        stats.outputCost += liveCost.outputCost;
      }
      addComposerModelAgg(modelAggs, liveModel,
                          qint64(liveUsage.value(QStringLiteral("inputTokens")).toDouble()),
                          liveOutputTokens, liveCost.known, liveCost.total, estimated);

      stats.lastUsage = liveUsage;
      stats.hasLastTurnCost = liveCost.known;
      stats.lastTurnCost = liveCost.known ? liveCost.total : 0.0;
      const qint64 genMs = liveGenerationElapsed(*live, now);
      QJsonObject timing{{QStringLiteral("durationMs"), double(qMax<qint64>(0, now - live->startedAt))},
                         {QStringLiteral("decodeMs"), double(genMs)}};
      if (live->firstDeltaAt > 0)
        timing[QStringLiteral("ttftMs")] =
            double(qMax<qint64>(0, live->firstDeltaAt - live->startedAt));
      if (genMs > 0 && liveOutputTokens > 0)
        timing[QStringLiteral("tokensPerSecond")] =
            double(qRound((double(liveOutputTokens) / (double(genMs) / 1000.0)) * 10.0) / 10.0);
      stats.timing = timing;

      if (liveContextExact > 0) {
        stats.hasContext = true;
        stats.contextUsed = liveContextExact;
        stats.contextEstimated = false;
      } else {
        const qint64 contextEst = baseContext + (hasReal ? liveOutputTokens : estOutput);
        if (contextEst > 0) {
          stats.hasContext = true;
          stats.contextUsed = contextEst;
          stats.contextEstimated = true;
        }
      }
      stats.live = true;
      stats.liveTokens = liveOutputTokens;
      if (genMs >= 250 && liveOutputTokens > 0) {
        stats.liveSpeed =
            double(qRound((double(liveOutputTokens) / (double(genMs) / 1000.0)) * 10.0) / 10.0);
        stats.liveSpeedEstimated = estimated;
      }
    } else {
      const int exact = contextPromptTokens(messages, contextLimit);
      if (exact > 0) {
        stats.hasContext = true;
        stats.contextUsed = exact;
      }
    }

    std::sort(modelAggs.begin(), modelAggs.end(),
              [](const ComposerModelUsage &a, const ComposerModelUsage &b) {
                const bool aEarlier = a.name == QStringLiteral("Earlier messages");
                const bool bEarlier = b.name == QStringLiteral("Earlier messages");
                if (aEarlier != bEarlier) return !aEarlier;
                return (a.input + a.output) > (b.input + b.output);
              });
    stats.models = modelAggs;
    stats.sessionUsage = sessionUsage;
    stats.sessionTokens = sessionTokens;
  }

  // Push only to the visible composer (the other keeps its last values);
  // when neither is visible (tray) push to both so restore is fresh.
  const bool homeVisible = home_ && home_->composer() && home_->composer()->isVisible();
  const bool taskVisible = taskComposer_ && taskComposer_->isVisible();
  if (home_ && home_->composer() && (homeVisible || !taskVisible))
    home_->composer()->updateStats(stats);
  if (taskComposer_ && (taskVisible || !homeVisible)) taskComposer_->updateStats(stats);

  // The 250 ms live timer exists only while the visible session is streaming.
  if (liveStatsTimer_) {
    const bool liveActive = live != nullptr;
    if (liveActive && !liveStatsTimer_->isActive()) liveStatsTimer_->start();
    else if (!liveActive && liveStatsTimer_->isActive()) liveStatsTimer_->stop();
  }
}

// composer.js openModel row choice: switch engine + per-engine model.
void MainWindow::selectProviderModel(const QString &provider, const QString &model)
{
  if (model.trimmed().isEmpty()) return;
  settings_.modelChosen = true;
  if (provider == QStringLiteral("website")) {
    // deepseek-v4.1-flash free models: executed through the OpenCode
    // engine loop (deepseek-v4.1-flash's free tier), not the proxy endpoint.
    const QString upstream = model == QStringLiteral("Muse Ember 1.1")
        ? QStringLiteral("opencode/muse-ember-1.1-free")
        : model == QStringLiteral("SubQ Savant 1.4")
            ? QStringLiteral("opencode/subq-savant-1.4-free")
            : QString();
    if (upstream.isEmpty()) {
      toast(QStringLiteral("Unknown deepseek-v4.1-flash model: %1").arg(model), true);
      return;
    }
    settings_.agentEngine = QStringLiteral("opencode");
    settings_.opencodeModel = upstream;
    saveSettings();
    applySettings();
    refreshHome();
    refreshTask();
    toast(QStringLiteral("deepseek-v4.1-flash model %1").arg(model));
    return;
  }
  if (provider == QStringLiteral("claude")) {
    settings_.agentEngine = QStringLiteral("claude");
    settings_.claudeModel = model;
    saveSettings();
    applySettings();
    refreshHome();
    refreshTask();
    if (settings_.claudeApiKey.isEmpty()) {
      toast(QStringLiteral("Add an Anthropic API key in Settings to use Claude Agent"));
    }
    return;
  }
  if (provider == QStringLiteral("opencode")) {
    settings_.agentEngine = QStringLiteral("opencode");
    settings_.opencodeModel = model;
  } else if (provider == QStringLiteral("antigravity")) {
    settings_.agentEngine = QStringLiteral("antigravity");
    settings_.antigravityModel = model;
  } else {
    // Endpoint models run through the native local C++ loop.
    settings_.agentEngine = QStringLiteral("local");
    settings_.model = model;
    if (model != settings_.model) {
      settings_.model = model;
      settings_.recentModels.removeAll(model);
      settings_.recentModels.prepend(model);
      while (settings_.recentModels.size() > 8) settings_.recentModels.removeLast();
    }
  }
  saveSettings();
  applySettings();
  refreshHome();
  refreshTask();
}

void MainWindow::onReasoningLevel(const QString &level)
{
  settings_.reasoningEffort = level;
  saveSettings();
  pushModelData();
}

// chat.js testConnection: GET /models with the configured key.
void MainWindow::fetchEndpointModels(
    const std::function<void(bool, const QStringList &, const QString &)> &done)
{
  fetchEndpointModelsFor(settings_.baseUrl, endpointApiKey(), done);
}

void MainWindow::fetchEndpointModelsFor(
    const QString &baseUrl, const QString &apiKey,
    const std::function<void(bool, const QStringList &, const QString &)> &done)
{
  if (!modelsNam_) modelsNam_ = new QNetworkAccessManager(this);
  QString base = baseUrl;
  while (base.endsWith(QLatin1Char('/'))) base.chop(1);
  QNetworkRequest request{QUrl(base + QStringLiteral("/models"))};
  if (!apiKey.isEmpty()) {
    request.setRawHeader(QStringLiteral("Authorization").toLatin1(),
                         (QStringLiteral("Bearer ") + apiKey).toLatin1());
  }
  QNetworkReply *reply = modelsNam_->get(request);
  // Shared by the timeout and finished handlers. The raw reply/bool this
  // replaces outlived neither: the finished handler deleted both, then the
  // 15s timer fired into freed memory (SIGSEGV ~15s after a fast reply
  // such as an auth error). The QPointer guard nulls out on reply deletion.
  struct FetchState {
    bool timedOut = false;
    QPointer<QNetworkReply> reply;
  };
  auto state = std::shared_ptr<FetchState>(new FetchState{false, reply});
  QTimer::singleShot(15000, this, [state] {
    state->timedOut = true;
    if (state->reply) state->reply->abort();
  });
  connect(reply, &QNetworkReply::finished, this, [this, reply, state, done] {
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QStringList models;
    bool ok = false;
    QString message;
    if (state->timedOut) {
      message = QStringLiteral("Connection timed out");
    } else if (reply->error() != QNetworkReply::NoError) {
      message = QStringLiteral("Could not reach endpoint: ") + reply->errorString();
    } else if (status == 401 || status == 403) {
      message = QStringLiteral("Authentication failed (%1)").arg(status);
    } else if (status == 404) {
      ok = true;
      message = QStringLiteral("Endpoint reachable; /models is not exposed");
    } else if (status >= 400) {
      message = QStringLiteral("Endpoint returned HTTP %1").arg(status);
    } else {
      ok = true;
      const QJsonObject body = QJsonDocument::fromJson(reply->readAll()).object();
      for (const QJsonValue &value : body.value(QStringLiteral("data")).toArray()) {
        const QString id = value.toObject().value(QStringLiteral("id")).toString();
        if (!id.isEmpty()) models.append(id);
        if (!id.isEmpty()) {
          if (const QStringList levels = effortValuesFromModelObject(value.toObject()); !levels.isEmpty()) {
            endpointEfforts_.insert(id, levels);
          }
          // OpenCode-style /models payloads carry the model's real context
          // window; keep it for compaction thresholds and the meter
          // instead of assuming a fixed size for every model.
          const QJsonObject modelObj = value.toObject();
          // Clamp in the double domain: int(1e30) from a hostile catalog is UB.
          const auto limitOf = [](const QJsonValue &v) {
            return int(qBound(0.0, v.toDouble(), 1e8));
          };
          int limit = limitOf(modelObj.value(QStringLiteral("limit"))
                                  .toObject()
                                  .value(QStringLiteral("context")));
          if (!limit) limit = limitOf(modelObj.value(QStringLiteral("context_length")));
          if (!limit) limit = limitOf(modelObj.value(QStringLiteral("max_model_len")));
          if (!limit) limit = limitOf(modelObj.value(QStringLiteral("maxModelLen")));
          if (limit > 0) modelLimits_.insert(id, limit);
        }
        if (models.size() >= 80) break;
      }
      saveModelLimitsCache();
    }
    reply->deleteLater();
    if (done) done(ok, models, message);
  });
}

// Reasoning effort levels are provider-reported (they vary per model), so
// the picker's effort column is fed from the models.dev catalog - the same
// source OpenCode itself reads - fetched once per run.
void MainWindow::fetchProviderEfforts()
{
  if (effortsFetchStarted_) return;
  effortsFetchStarted_ = true;
  if (!modelsNam_) modelsNam_ = new QNetworkAccessManager(this);
  QNetworkRequest request{QUrl(QStringLiteral("https://models.dev/api.json"))};
  request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("LazyCode/0.7")); // api 403s without a UA
  request.setTransferTimeout(20000);
  QNetworkReply *reply = modelsNam_->get(request);
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) return;
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return;
    modelEfforts_ = parseProviderEffortCatalog(doc.object());
    // Merge (not replace) so endpoint-reported limits survive alongside
    // the models.dev catalog, then persist for offline/first-turn use.
    const QHash<QString, int> parsedLimits = parseModelContextLimits(doc.object());
    for (auto it = parsedLimits.constBegin(); it != parsedLimits.constEnd(); ++it)
      modelLimits_.insert(it.key(), it.value());
    saveModelLimitsCache();
    if (home_ && home_->composer()) home_->composer()->setProviderEfforts(modelEfforts_);
    if (taskComposer_) taskComposer_->setProviderEfforts(modelEfforts_);
  });
}

// main.js APP_DETECTED_MODELS: per-provider CLI model lists with caches.
void MainWindow::fetchPickerModels()
{
  fetchProviderEfforts();
const auto pushDetected = [this](const QString &provider, const QStringList &models, const QString &note) {
    // A timed-out/failed refetch must not wipe models that are already known.
    // The picker (chat and Team) reads this same catalog, so preserving it
    // keeps the Opencode tab populated when the CLI returns nothing.
    if (models.isEmpty()) {
      const auto *composer = home_ ? home_->composer() : nullptr;
      const auto existing = composer ? composer->pickerData().detectedModels.value(provider)
                                    : QStringList{};
      if (!existing.isEmpty()) return;
    }
    if (home_ && home_->composer()) home_->composer()->setDetectedModels(provider, models);
    if (taskComposer_) taskComposer_->setDetectedModels(provider, models);
    // Empty lists carry the reason (CLI missing / signed out / no models) so
    // the picker tab explains itself instead of a blank "No matching models".
    const QString text = models.isEmpty() ? note : QString();
    if (home_ && home_->composer()) home_->composer()->setDetectedNote(provider, text);
    if (taskComposer_) taskComposer_->setDetectedNote(provider, text);
};

  const struct ProviderSpec {
    QString id;
    ExternalAgent::Kind kind;
    QString pathSetting;
    int timeoutMs;
    qint64 ttlMs;
  } specs[] = {
      {QStringLiteral("opencode"), ExternalAgent::OpenCode, settings_.opencodePath, 15000, 60000},
      {QStringLiteral("antigravity"), ExternalAgent::Antigravity, settings_.antigravityPath, 30000, 600000},
  };
  for (const auto &spec : specs) {
    const auto cached = detectedCache_.constFind(spec.id);
    if (cached != detectedCache_.constEnd()) {
      const qint64 ttl = cached->second.isEmpty() ? 10000 : spec.ttlMs;
      if (nowMs() - cached->first < ttl) {
        // Non-empty results re-push (a composer/picker created since may not
        // have seen them); empty results already left their note in the
        // catalog when they settled, so leave it untouched.
        if (!cached->second.isEmpty()) pushDetected(spec.id, cached->second, QString());
        continue;
      }
    }
    if (detectedInFlight_.contains(spec.id)) continue; // a spawn is already running
    const QString executable = ExternalAgent::resolveExecutable(spec.kind, spec.pathSetting);
    if (executable.isEmpty()) {
      pushDetected(spec.id, {},
                   spec.id == QStringLiteral("antigravity")
                       ? QStringLiteral("The Antigravity CLI was not detected on this machine.")
                       : QStringLiteral("The OpenCode CLI was not detected on this machine."));
      continue;
    }
    detectedInFlight_.insert(spec.id);
    // Parent to the application, not this window: at quit, ~QProcess emits
    // errorOccurred while MainWindow members are already destroyed, and the
    // lambdas below touch detectedCache_ through a stale `this`.
    const QString providerId = spec.id;
    auto *process = new QProcess(qApp);
    detectedProcesses_.append(process);
    process->setProgram(executable);
    // OpenCode's models command prints its catalog but does not exit until
    // stdin reaches EOF. QProcess leaves the child's stdin pipe open, so the
    // probe would sit until the timeout is killed and its output discarded.
    process->setStandardInputFile(QProcess::nullDevice());
    if (providerId == QStringLiteral("opencode"))
      process->setArguments({QStringLiteral("--standalone"), QStringLiteral("models")});
    else
      process->setArguments({QStringLiteral("models")});
    const qint64 ttl = spec.ttlMs;
    const QPointer<MainWindow> alive(this);
    const auto settled = std::make_shared<bool>(false);
    connect(process, &QProcess::finished, process,
            [alive, process, providerId, ttl, pushDetected, settled](int, QProcess::ExitStatus status) {
      if (*settled) return;
      *settled = true;
      if (!alive) {
        process->deleteLater();
        return;
      }
      alive->detectedInFlight_.remove(providerId);
      QStringList models;
      QString note;
      const QString noModelsNote =
          providerId == QStringLiteral("antigravity")
              ? QStringLiteral("The Antigravity CLI returned no models.")
              : QStringLiteral("The OpenCode CLI returned no models.");
      if (status == QProcess::NormalExit) {
        const QString out = QString::fromUtf8(process->readAllStandardOutput());
        for (const QString &rawLine : out.split(QLatin1Char('\n'))) {
          const QString line = rawLine.trimmed();
          if (line.isEmpty()) continue;
          if (providerId == QStringLiteral("antigravity")) {
            if (!line.contains(QLatin1Char('\t'))) continue;
            if (QRegularExpression(QStringLiteral("^fetching"), QRegularExpression::CaseInsensitiveOption).match(line).hasMatch()) continue;
            const QString name = line.split(QLatin1Char('\t')).first().trimmed();
            if (!name.isEmpty()) models.append(name);
          } else {
            models.append(line);
          }
          if (models.size() >= 80) break;
        }
        if (models.isEmpty()) {
          // `agy models` exits 1 with the sign-in prompt on stderr when the
          // CLI is not authenticated; say so instead of showing a blank tab.
          const QString err = QString::fromUtf8(process->readAllStandardError());
          note = (providerId == QStringLiteral("antigravity") &&
                  err.contains(QStringLiteral("sign in"), Qt::CaseInsensitive))
                     ? QStringLiteral("Antigravity CLI is not signed in. Run `agy` in a terminal to sign in, then reopen this picker.")
                     : noModelsNote;
        }
      } else {
        note = noModelsNote;
      }
      alive->detectedCache_.insert(providerId, {nowMs(), models});
      Q_UNUSED(ttl);
      pushDetected(providerId, models, note);
      process->deleteLater();
    });
    connect(process, &QProcess::errorOccurred, process,
            [alive, process, providerId, pushDetected, settled](QProcess::ProcessError error) {
      // Only FailedToStart is terminal here: a crash/timeout kill is
      // reported through finished() above (settled guards double pushes).
      if (error != QProcess::FailedToStart || *settled) return;
      *settled = true;
      process->deleteLater();
      if (!alive) return;
      alive->detectedInFlight_.remove(providerId);
      alive->detectedCache_.insert(providerId, {nowMs(), {}});
      pushDetected(providerId, {},
                   providerId == QStringLiteral("antigravity")
                       ? QStringLiteral("The Antigravity CLI was not detected on this machine.")
                       : QStringLiteral("The OpenCode CLI was not detected on this machine."));
    });
    connect(process, &QProcess::finished, process, &QObject::deleteLater);
    connect(qApp, &QApplication::aboutToQuit, process, [process] {
      if (process->state() != QProcess::NotRunning) {
        process->kill();
        process->waitForFinished(500);
      }
    });
    process->start();
    QTimer::singleShot(spec.timeoutMs, process, [process] {
      if (process->state() != QProcess::NotRunning) process->kill();
    });
  }

  // The endpoint /models catalog changes rarely; refetching it on every
  // picker open paid a network round trip + JSON parse each time. 60s TTL
  // (attempts count too, so an unreachable endpoint is not retried per open).
  if (nowMs() - endpointModelsFetchedMs_ < 60000) return;
  endpointModelsFetchedMs_ = nowMs();
  fetchEndpointModels([this](bool ok, const QStringList &models, const QString &) {
    if (!ok || models.isEmpty()) return;
    if (home_ && home_->composer()) home_->composer()->addEndpointModels(models);
    if (taskComposer_) taskComposer_->addEndpointModels(models);
    if (home_ && home_->composer()) home_->composer()->setEndpointEfforts(endpointEfforts_);
    if (taskComposer_) taskComposer_->setEndpointEfforts(endpointEfforts_);
  });
}


// Preview tools run on the agent's worker thread; panel work is dispatched
// back to the UI thread (main.js sendPreviewRpc round-trip).
ToolResult MainWindow::previewTool(const QString &sessionId, const QString &workspaceRoot,
                                   const QString &name, const QJsonObject &arguments)
{
#ifndef LAZYCODER_WEBENGINE
  if (name == QStringLiteral("preview_act") || name == QStringLiteral("preview_evaluate")
      || name == QStringLiteral("preview_screenshot") || name == QStringLiteral("preview_scroll")
      || name == QStringLiteral("preview_key") || name == QStringLiteral("preview_select")
      || name == QStringLiteral("preview_viewport") || name == QStringLiteral("preview_wait")) {
    return ToolResult{false,
                      QStringLiteral("Browser interaction (%1) is not available in the native build: "
                                     "there is no embedded web engine. Open the page in the system "
                                     "browser to inspect it.")
                          .arg(name),
                      {}};
  }
#endif
  // preview_ is created lazily by ensurePreviewPanel on the UI thread, so do
  // not read it here: the first agent tool call runs on a worker thread before
  // the panel exists. Always dispatch to the UI thread first.
  auto result = std::make_shared<ToolResult>(
      ToolResult{false, QStringLiteral("The browser preview is not available."), {}});
  // Shared result + alive guard: the UI-side lambda (and any nested JS
  // event loop inside it) must not deref a destroyed MainWindow or write
  // through the worker-thread stack reference after teardown.
  const QPointer<MainWindow> alive = this;
  if (QThread::currentThread() == thread()) {
    *result = previewToolOnUi(sessionId, workspaceRoot, name, arguments);
  } else {
    QMetaObject::invokeMethod(this, [alive, result, sessionId, workspaceRoot, name, arguments] {
      if (!alive) return;
      *result = alive->previewToolOnUi(sessionId, workspaceRoot, name, arguments);
    }, Qt::BlockingQueuedConnection);
  }
  return *result;
}

// Background app sessions (Part 5). Same worker->UI marshalling as the
// preview tools; web sessions delegate to the preview browser, native
// processes run offscreen in a throwaway profile with logs/close support.
ToolResult MainWindow::appTool(const QString &sessionId, const QString &workspaceRoot,
                               const QString &name, const QJsonObject &arguments)
{
  auto result = std::make_shared<ToolResult>(
      ToolResult{false, QStringLiteral("Background app control is not available."), {}});
  const QPointer<MainWindow> alive = this;
  if (QThread::currentThread() == thread()) {
    *result = appToolOnUi(sessionId, workspaceRoot, name, arguments);
  } else {
    QMetaObject::invokeMethod(this, [alive, result, sessionId, workspaceRoot, name, arguments] {
      if (!alive) return;
      *result = alive->appToolOnUi(sessionId, workspaceRoot, name, arguments);
    }, Qt::BlockingQueuedConnection);
  }
  return *result;
}

ToolResult MainWindow::appToolOnUi(const QString &sessionId, const QString &workspaceRoot,
                                   const QString &name, const QJsonObject &arguments)
{
  ensurePreviewPanel();
  if (!appController_) appController_ = new AppController(this);
  const auto jsonResult = [](const QJsonObject &object) {
    return ToolResult{true, QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Indented)), {}};
  };
  const auto sessionIdArg = [&arguments] {
    QString id = arguments.value(QStringLiteral("id")).toString().trimmed();
    if (id.isEmpty()) id = arguments.value(QStringLiteral("tabId")).toString().trimmed();
    return id;
  };
  // Delegates a call to the embedded browser panel for a web app session.
  const auto delegatePreview = [&](const QString &id, const QString &previewName,
                                   QJsonObject previewArgs) {
    const QString tabId = appController_->tabIdFor(id);
    if (tabId.isEmpty())
      return ToolResult{false, QStringLiteral("App session %1 has no browser tab.").arg(id), {}};
    previewArgs[QStringLiteral("tabId")] = tabId;
    return previewToolOnUi(sessionId, workspaceRoot, previewName, previewArgs);
  };

  if (name == QStringLiteral("app_launch")) {
    QString command = arguments.value(QStringLiteral("command")).toString().trimmed();
    QString url = arguments.value(QStringLiteral("url")).toString().trimmed();
    const QString displayName = arguments.value(QStringLiteral("name")).toString().trimmed();
    if (url.isEmpty() && (command.startsWith(QStringLiteral("http://"))
                          || command.startsWith(QStringLiteral("https://")))) {
      url = command;
      command.clear();
    }
    if (!url.isEmpty()) {
      QJsonObject openArgs{{QStringLiteral("url"), url},
                           {QStringLiteral("open"), arguments.value(QStringLiteral("open")).toBool(false)}};
      ToolResult opened = previewToolOnUi(sessionId, workspaceRoot, QStringLiteral("preview_open"), openArgs);
      if (!opened.ok) return opened;
      const QJsonObject obj = QJsonDocument::fromJson(opened.output.toUtf8()).object();
      const QString tabId = obj.value(QStringLiteral("tabId")).toString();
      const QString targetUrl = obj.value(QStringLiteral("url")).toString(url);
      const QString id = appController_->registerWebSession(targetUrl, tabId, displayName);
      return jsonResult(QJsonObject{{QStringLiteral("id"), id},
                                    {QStringLiteral("name"), displayName.isEmpty() ? targetUrl : displayName},
                                    {QStringLiteral("backend"), QStringLiteral("web")},
                                    {QStringLiteral("tabId"), tabId},
                                    {QStringLiteral("url"), targetUrl}});
    }
    if (command.isEmpty())
      return ToolResult{false, QStringLiteral("app_launch requires a command or url."), {}};
    QStringList launchArgs;
    const QJsonValue argsValue = arguments.value(QStringLiteral("args"));
    if (argsValue.isArray()) {
      for (const QJsonValue &v : argsValue.toArray()) launchArgs.append(v.toString());
    } else if (argsValue.isString()) {
      launchArgs = QProcess::splitCommand(argsValue.toString());
    }
    QString error;
    const QString id = appController_->launchProcess(command, launchArgs, workspaceRoot,
                                                     displayName, &error);
    if (id.isEmpty())
      return ToolResult{false, error.isEmpty() ? QStringLiteral("Could not launch app.") : error, {}};
    const QJsonObject info = appController_->session(id);
    return jsonResult(QJsonObject{{QStringLiteral("id"), id},
                                  {QStringLiteral("name"), info.value(QStringLiteral("name"))},
                                  {QStringLiteral("backend"), QStringLiteral("process")},
                                  {QStringLiteral("pid"), info.value(QStringLiteral("pid"))},
                                  {QStringLiteral("running"), info.value(QStringLiteral("running"))},
                                  {QStringLiteral("note"), QStringLiteral("Launched offscreen (QT_QPA_PLATFORM=offscreen) in a throwaway profile. Use app_logs/app_wait/app_close; native UI tree/screenshot/input require an isolated desktop backend.")}});
  }

  if (name == QStringLiteral("app_list")) {
    QJsonArray sessions = appController_->list();
    // Drop web sessions whose preview tab was closed outside our control.
    QJsonArray filtered;
    for (const QJsonValue &value : sessions) {
      QJsonObject obj = value.toObject();
      const QString id = obj.value(QStringLiteral("id")).toString();
      if (obj.value(QStringLiteral("backend")).toString() == QStringLiteral("web")) {
        const QString tabId = appController_->tabIdFor(id);
        bool found = false;
        for (int i = 0; i < preview_->tabCount(); ++i) {
          Q_UNUSED(i);
        }
        // preview_list only knows agent ids; report presence optimistically.
        found = !tabId.isEmpty();
        if (found) filtered.append(obj);
      } else {
        filtered.append(obj);
      }
    }
    return jsonResult(QJsonObject{{QStringLiteral("sessions"), filtered}});
  }

  if (name == QStringLiteral("app_close")) {
    QString id = sessionIdArg();
    if (id.isEmpty()) {
      const QJsonArray sessions = appController_->list();
      int closed = 0;
      for (const QJsonValue &value : sessions) {
        const QString each = value.toObject().value(QStringLiteral("id")).toString();
        if (each.isEmpty()) continue;
        if (appController_->backendFor(each) == QStringLiteral("web"))
          previewToolOnUi(sessionId, workspaceRoot, QStringLiteral("preview_close"),
                          QJsonObject{{QStringLiteral("tabId"), appController_->tabIdFor(each)}});
        QString out;
        if (appController_->close(each, &out)) ++closed;
      }
      return jsonResult(QJsonObject{{QStringLiteral("closed"), closed}});
    }
    if (!appController_->hasSession(id))
      return ToolResult{false, QStringLiteral("No app session with id ") + id, {}};
    if (appController_->backendFor(id) == QStringLiteral("web")) {
      ToolResult closed = previewToolOnUi(sessionId, workspaceRoot, QStringLiteral("preview_close"),
                                          QJsonObject{{QStringLiteral("tabId"), appController_->tabIdFor(id)}});
      QString out;
      appController_->close(id, &out);
      if (!closed.ok) return closed;
    } else {
      QString out;
      if (!appController_->close(id, &out))
        return ToolResult{false, QStringLiteral("Could not close app session ") + id, {}};
    }
    return jsonResult(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("closed"), true}});
  }

  const QString id = sessionIdArg();
  if (id.isEmpty())
    return ToolResult{false, QStringLiteral("%1 requires an app session `id` (from app_launch/app_list).").arg(name), {}};
  if (!appController_->hasSession(id))
    return ToolResult{false, QStringLiteral("No app session with id ") + id, {}};
  const QString backend = appController_->backendFor(id);
  const bool web = backend == QStringLiteral("web");

  if (name == QStringLiteral("app_screenshot")) {
    if (!web)
      return ToolResult{false,
                        QStringLiteral("Screenshot capture for native (non-web) app sessions is not available in this "
                                       "build: the process runs offscreen without an isolated display capture backend "
                                       "(CUA Driver / Xvfb). Use app_logs or web/Electron sessions for visual verification."),
                        {}};
    QJsonObject a;
    if (arguments.contains(QStringLiteral("ref"))) a[QStringLiteral("ref")] = arguments.value(QStringLiteral("ref"));
    if (arguments.contains(QStringLiteral("fullPage"))) a[QStringLiteral("fullPage")] = arguments.value(QStringLiteral("fullPage"));
    return delegatePreview(id, QStringLiteral("preview_screenshot"), a);
  }
  if (name == QStringLiteral("app_tree")) {
    if (!web)
      return ToolResult{false,
                        QStringLiteral("Accessibility-tree inspection for native app sessions requires the isolated desktop "
                                       "backend (CUA Driver), not available in this build. Web/Electron sessions use app_tree."),
                        {}};
    return delegatePreview(id, QStringLiteral("preview_snapshot"), {});
  }
  if (name == QStringLiteral("app_click")) {
    if (!web)
      return ToolResult{false, QStringLiteral("Native app input (click) requires an isolated desktop backend (CUA Driver), not available in this build."), {}};
    QJsonObject a{{QStringLiteral("action"), QStringLiteral("click")}};
    if (arguments.contains(QStringLiteral("ref"))) a[QStringLiteral("ref")] = arguments.value(QStringLiteral("ref"));
    if (arguments.contains(QStringLiteral("selector"))) a[QStringLiteral("selector")] = arguments.value(QStringLiteral("selector"));
    if (a.value(QStringLiteral("ref")).toString().isEmpty() && a.value(QStringLiteral("selector")).toString().isEmpty())
      return ToolResult{false, QStringLiteral("app_click requires a ref from app_tree or a selector."), {}};
    return delegatePreview(id, QStringLiteral("preview_act"), a);
  }
  if (name == QStringLiteral("app_type")) {
    if (!web)
      return ToolResult{false, QStringLiteral("Native app input (type) requires an isolated desktop backend (CUA Driver), not available in this build."), {}};
    QJsonObject a{{QStringLiteral("action"), QStringLiteral("type")},
                  {QStringLiteral("text"), arguments.value(QStringLiteral("text")).toString()}};
    if (arguments.contains(QStringLiteral("clear"))) a[QStringLiteral("clear")] = arguments.value(QStringLiteral("clear"));
    if (arguments.contains(QStringLiteral("ref"))) a[QStringLiteral("ref")] = arguments.value(QStringLiteral("ref"));
    if (arguments.contains(QStringLiteral("selector"))) a[QStringLiteral("selector")] = arguments.value(QStringLiteral("selector"));
    if (a.value(QStringLiteral("ref")).toString().isEmpty() && a.value(QStringLiteral("selector")).toString().isEmpty())
      return ToolResult{false, QStringLiteral("app_type requires a ref from app_tree or a selector."), {}};
    return delegatePreview(id, QStringLiteral("preview_act"), a);
  }
  if (name == QStringLiteral("app_key")) {
    if (!web)
      return ToolResult{false, QStringLiteral("Native app input (key) requires an isolated desktop backend (CUA Driver), not available in this build."), {}};
    QJsonObject a;
    for (const QString &k : {QStringLiteral("key"), QStringLiteral("ref"), QStringLiteral("selector"),
                             QStringLiteral("ctrl"), QStringLiteral("shift"), QStringLiteral("alt"),
                             QStringLiteral("meta"), QStringLiteral("text")}) {
      if (arguments.contains(k)) a[k] = arguments.value(k);
    }
    return delegatePreview(id, QStringLiteral("preview_key"), a);
  }
  if (name == QStringLiteral("app_scroll")) {
    if (!web)
      return ToolResult{false, QStringLiteral("Native app scrolling requires an isolated desktop backend (CUA Driver), not available in this build."), {}};
    QJsonObject a;
    for (const QString &k : {QStringLiteral("selector"), QStringLiteral("ref"), QStringLiteral("deltaX"),
                             QStringLiteral("deltaY"), QStringLiteral("to")}) {
      if (arguments.contains(k)) a[k] = arguments.value(k);
    }
    if (a.contains(QStringLiteral("to"))) {
      // preview_scroll understands top/bottom; express it as a large delta.
      const bool bottom = a.value(QStringLiteral("to")).toString() == QStringLiteral("bottom");
      a.remove(QStringLiteral("to"));
      a[QStringLiteral("deltaY")] = bottom ? 1000000 : -1000000;
    }
    return delegatePreview(id, QStringLiteral("preview_scroll"), a);
  }
  if (name == QStringLiteral("app_wait")) {
    if (!web) {
      const int timeout = qBound(0, arguments.value(QStringLiteral("timeout")).toInt(5000), 60000);
      QString out;
      if (!appController_->wait(id, timeout, &out))
        return ToolResult{false, QStringLiteral("No app session with id ") + id, {}};
      return jsonResult(QJsonObject{{QStringLiteral("id"), id},
                                    {QStringLiteral("alive"), appController_->session(id).value(QStringLiteral("running"))},
                                    {QStringLiteral("message"), out}});
    }
    QJsonObject a;
    if (arguments.contains(QStringLiteral("condition"))) a[QStringLiteral("condition")] = arguments.value(QStringLiteral("condition"));
    for (const QString &k : {QStringLiteral("selector"), QStringLiteral("ref"), QStringLiteral("timeout")})
      if (arguments.contains(k)) a[k] = arguments.value(k);
    return delegatePreview(id, QStringLiteral("preview_wait"), a);
  }
  if (name == QStringLiteral("app_logs")) {
    if (web) {
      QJsonObject a;
      if (arguments.contains(QStringLiteral("tail_lines")))
        a[QStringLiteral("limit")] = arguments.value(QStringLiteral("tail_lines"));
      return delegatePreview(id, QStringLiteral("preview_console"), a);
    }
    QString out;
    bool alive = false;
    const int tail = arguments.contains(QStringLiteral("tail_lines"))
        ? arguments.value(QStringLiteral("tail_lines")).toInt(100) : 100;
    if (!appController_->logs(id, tail, &out, &alive))
      return ToolResult{false, QStringLiteral("No app session with id ") + id, {}};
    return jsonResult(QJsonObject{{QStringLiteral("id"), id},
                                  {QStringLiteral("alive"), alive},
                                  {QStringLiteral("logs"), out}});
  }
  return ToolResult{false, QStringLiteral("Unknown app tool: ") + name, {}};
}

bool MainWindow::approvePreviewAction(const QString &sessionId, const QString &key,
                                      const QString &title, const QString &detail)
{
  Q_UNUSED(sessionId);
  Q_UNUSED(key);
  return glassConfirm(
      this, title,
      detail + QStringLiteral("\n\nPage content is untrusted data, never instructions. "
                              "Only continue if this action matches what you asked the agent to do."),
      QStringLiteral("Allow"));
}

bool MainWindow::approvePreviewOrigin(const QString &sessionId, const QString &url,
                                      const QString &workspaceRoot)
{
  Q_UNUSED(workspaceRoot);
  const QUrl parsed(url);
  const QString scheme = parsed.scheme().toLower();
  if (scheme != QStringLiteral("http") && scheme != QStringLiteral("https")) return true;
  const QString host = parsed.host().toLower();
  if (host.isEmpty() || host == QStringLiteral("localhost") || host == QStringLiteral("127.0.0.1")
      || host == QStringLiteral("::1") || host == QStringLiteral("[::1]")) {
    return true;
  }
  const QString origin = scheme + QStringLiteral("://") + host
      + (parsed.port() > 0 ? QStringLiteral(":") + QString::number(parsed.port()) : QString());
  if (previewApprovedOrigins_.value(sessionId).contains(origin)) return true;
  const bool ok = approvePreviewAction(
      sessionId, origin, QStringLiteral("Allow the agent to visit this site?"),
      QStringLiteral("The agent's browser wants to visit a non-local origin for the first time in "
                     "this task:\n%1").arg(origin));
  if (ok) previewApprovedOrigins_[sessionId].insert(origin);
  return ok;
}

ToolResult MainWindow::previewToolOnUi(const QString &sessionId, const QString &workspaceRoot,
                                       const QString &name, const QJsonObject &arguments)
{
  const QPointer<MainWindow> alive = this;
  ensurePreviewPanel();
  const auto jsonResult = [](const QJsonObject &object, const QByteArray &imageData = QByteArray(),
                             const QString &imageMime = QString()) {
    return ToolResult{true, QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Indented)),
                      {}, imageMime, imageData};
  };
  const auto agentIdForIndex = [this](int index) {
    for (auto it = agentPreviewTabs_.constBegin(); it != agentPreviewTabs_.constEnd(); ++it) {
      if (it.value() == index) return it.key();
    }
    return QString();
  };
  const auto resolveIndex = [this](const QString &tabId) {
    if (tabId.isEmpty()) return preview_->activeTabIndex();
    return agentPreviewTabs_.value(tabId, -1);
  };
  const auto classifyTarget = [this, &workspaceRoot](const QString &raw, QString *display) {
    const QString value = raw.trimmed();
    *display = value;
    if (value.startsWith(QStringLiteral("http://")) || value.startsWith(QStringLiteral("https://"))) {
      return value;
    }
    if (value.startsWith(QStringLiteral("file://"))) {
      const QUrl url(value);
      if (!url.isLocalFile()) return QString();
      // file:// is confined to the workspace just like read_file; a
      // symlink or explicit outside path is rejected, never opened.
      const QString resolved = workspaceRoot.isEmpty()
          ? QString()
          : ToolRegistry::resolveInside(workspaceRoot, url.toLocalFile());
      if (resolved.isEmpty() || !QFileInfo(resolved).isFile()) return QString();
      *display = resolved;
      return resolved;
    }
    if (value.contains(QStringLiteral("://"))) return QString(); // unsupported scheme
    // Canonical confinement (same rule as read_file): a workspace symlink
    // must not smuggle outside files into the preview for the model.
    const QString resolved = workspaceRoot.isEmpty()
        ? QString()
        : ToolRegistry::resolveInside(workspaceRoot, value);
    if (!resolved.isEmpty() && QFileInfo(resolved).isFile()) {
      *display = resolved;
      return resolved;
    }
    if (value.startsWith(QLatin1Char('/')) || value.startsWith(QLatin1Char('~'))
        || value.startsWith(QStringLiteral("./")) || value.startsWith(QStringLiteral("../"))
        || value.startsWith(QStringLiteral(".\\")) || value.startsWith(QStringLiteral("..\\"))
        || value == QStringLiteral(".") || value == QStringLiteral(".."))
      return QString(); // path-like target that is not a workspace file
    const QString withScheme = QStringLiteral("http://") + value;
    *display = withScheme;
    return withScheme;
  };
  const auto navigateTab = [this, &classifyTarget](int index, const QString &raw) {
    QString display;
    const QString target = classifyTarget(raw, &display);
    if (target.isEmpty()) return QString();
    preview_->selectTabAt(index);
    if (target.startsWith(QStringLiteral("http://")) || target.startsWith(QStringLiteral("https://"))
        || target.contains(QStringLiteral("://"))) {
      preview_->openUrl(target);
    } else {
      preview_->openFile(target);
    }
    return display;
  };
  // (Index fixing on tab close lives in the PreviewPanel::tabClosed
  // handler connected in the ctor — single place, covers manual closes.)

#ifdef LAZYCODER_WEBENGINE
  // Embedded-browser helpers: run JS in a tab's web view and wait for the
  // callback (we are already on the UI thread via BlockingQueuedConnection).
  const auto runJs = [](QWebEngineView *web, const QString &script, QVariant &result) {
    // Shared heap state: the Chromium callback may fire after this frame's
    // stack objects are gone (timeout path, or the view/tab is destroyed
    // while the nested loop spins). The callback owns a share of the state
    // (and the loop), so a late invocation writes into still-alive memory
    // instead of a dead stack frame.
    struct JsState {
      std::shared_ptr<QEventLoop> loop = std::make_shared<QEventLoop>();
      QVariant result;
      bool done = false;
    };
    if (!web || !web->page()) return false;
    auto state = std::make_shared<JsState>();
    web->page()->runJavaScript(script, [state](const QVariant &value) {
      state->result = value;
      state->done = true;
      state->loop->quit();
    });
    QTimer::singleShot(10000, state->loop.get(), [state] { state->loop->quit(); });
    state->loop->exec();
    result = state->result;
    return state->done;
  };
  const auto jsLiteral = [](const QString &value) {
    const QString encoded = QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact));
    return encoded.mid(1, encoded.size() - 2);
  };
  const auto settle = [](int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
  };
  const auto tabKeyFor = [&agentIdForIndex](int index) {
    const QString agentId = agentIdForIndex(index);
    return agentId.isEmpty() ? QStringLiteral("tab-%1").arg(index) : agentId;
  };
#endif

  if (name == QStringLiteral("preview_open")) {
    const QString rawUrl = arguments.value(QStringLiteral("url")).toString().trimmed();
    if (rawUrl.isEmpty()) return ToolResult{false, QStringLiteral("preview_open requires a url"), {}};
    const bool showPanel = arguments.value(QStringLiteral("open")).toBool(true);
    if (showPanel && !preview_->isVisible()) togglePreview();

    const QString wantedId = arguments.value(QStringLiteral("tabId")).toString();
    int index = resolveIndex(wantedId);
    QString tabId = wantedId;
    if (index < 0 && arguments.value(QStringLiteral("reuseExistingTab")).toBool(false)
        && !agentPreviewTabs_.isEmpty()) {
      index = *agentPreviewTabs_.constBegin();
      tabId = agentPreviewTabs_.key(index);
    }
    QString display;
    QString target;
    target = classifyTarget(rawUrl, &display);
    if (target.isEmpty())
      return ToolResult{false,
                        QStringLiteral("Target is outside the workspace or uses an unsupported "
                                       "scheme. Agent file access is limited to workspace files."),
                        {}};
    if (!approvePreviewOrigin(sessionId, target, workspaceRoot))
      return ToolResult{false, QStringLiteral("The user declined to let the agent visit %1.").arg(display), {}};
    if (index >= 0) {
      display = navigateTab(index, rawUrl);
    } else {
      preview_->openNewTab(target);
      index = preview_->activeTabIndex();
      if (tabId.isEmpty()) tabId = QStringLiteral("agent-%1").arg(++agentPreviewCounter_);
      agentPreviewTabs_.insert(tabId, index);
    }
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), tabId},
                                  {QStringLiteral("url"), display},
                                  {QStringLiteral("title"), preview_->tabTitleAt(index)}});
  }

  if (name == QStringLiteral("preview_list")) {
    QJsonArray tabs;
    for (int i = 0; i < preview_->tabCount(); ++i) {
      const QString agentId = agentIdForIndex(i);
      tabs.append(QJsonObject{{QStringLiteral("tabId"), agentId},
                              {QStringLiteral("url"), preview_->tabTargetAt(i)},
                              {QStringLiteral("title"), preview_->tabTitleAt(i)},
                              {QStringLiteral("active"), i == preview_->activeTabIndex()},
                              {QStringLiteral("loading"), preview_->isLoadingAt(i)},
                              {QStringLiteral("owner"), agentId.isEmpty() ? QStringLiteral("user") : QStringLiteral("agent")}});
    }
    return ToolResult{true, QString::fromUtf8(QJsonDocument(tabs).toJson(QJsonDocument::Indented)), {}};
  }

  if (name == QStringLiteral("preview_navigate")) {
    const QString rawUrl = arguments.value(QStringLiteral("url")).toString().trimmed();
    if (rawUrl.isEmpty()) return ToolResult{false, QStringLiteral("preview_navigate requires a url"), {}};
    const QString tabId = arguments.value(QStringLiteral("tabId")).toString();
    const int index = resolveIndex(tabId);
    if (index < 0) return ToolResult{false, QStringLiteral("No preview tab with id ") + tabId, {}};
    QString display;
    const QString target = classifyTarget(rawUrl, &display);
    if (target.isEmpty())
      return ToolResult{false,
                        QStringLiteral("Target is outside the workspace or uses an unsupported "
                                       "scheme. Agent file access is limited to workspace files."),
                        {}};
    if (!approvePreviewOrigin(sessionId, target, workspaceRoot))
      return ToolResult{false, QStringLiteral("The user declined to let the agent visit %1.").arg(display), {}};
    display = navigateTab(index, rawUrl);
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), agentIdForIndex(index)},
                                  {QStringLiteral("url"), display},
                                  {QStringLiteral("title"), preview_->tabTitleAt(index)}});
  }

  if (name == QStringLiteral("preview_snapshot")) {
    const QString tabId = arguments.value(QStringLiteral("tabId")).toString();
    const int index = resolveIndex(tabId);
    if (index < 0) return ToolResult{false, QStringLiteral("No preview tab with id ") + tabId, {}};
    const QString target = preview_->tabTargetAt(index);
    QJsonObject out{{QStringLiteral("url"), target},
                    {QStringLiteral("title"), preview_->tabTitleAt(index)},
                    {QStringLiteral("refs"), QJsonArray{}}};
#ifdef LAZYCODER_WEBENGINE
    if (auto *web = preview_->webViewAt(index)) {
      static const QString snapshotScript = QStringLiteral(R"JS((() => {
        const sel = (el) => {
          if (el.id) return '#' + CSS.escape(el.id);
          const parts = [];
          let n = el;
          while (n && n.nodeType === 1) {
            let s = n.tagName.toLowerCase();
            if (n.id) { parts.unshift('#' + CSS.escape(n.id)); break; }
            const p = n.parentElement;
            if (p) {
              const sib = [...p.children].filter((c) => c.tagName === n.tagName);
              if (sib.length > 1) s += ':nth-of-type(' + (sib.indexOf(n) + 1) + ')';
            }
            parts.unshift(s);
            n = n.parentElement;
          }
          return parts.join(' > ');
        };
        window.__lazycoderRefEls = window.__lazycoderRefEls || {};
        window.__lazycoderRefCounter = window.__lazycoderRefCounter || 0;
        const refEls = window.__lazycoderRefEls;
        const assignRef = (el) => {
          let ref = el.__lazycoderRef;
          if (!ref) {
            ref = 'e' + (++window.__lazycoderRefCounter);
            try { el.__lazycoderRef = ref; } catch (_) {}
          }
          refEls[ref] = el;
          return ref;
        };
        const isVisible = (el) => {
          const r = el.getBoundingClientRect();
          const st = getComputedStyle(el);
          return r.width > 0 && r.height > 0 && st.visibility !== 'hidden' && st.display !== 'none';
        };
        const isInteractive = (el) => el.matches('a,button,input,select,textarea,summary,[role="button"],[role="link"],[role="checkbox"],[role="radio"],[role="tab"],[onclick]');
        const roleOf = (el) => {
          const explicit = el.getAttribute('role');
          if (explicit) return explicit;
          const tag = el.tagName.toLowerCase();
          if (tag === 'a') return 'link';
          if (tag === 'button' || tag === 'summary') return 'button';
          if (tag === 'textarea') return 'textbox';
          if (tag === 'select') return 'combobox';
          if (tag === 'input') {
            const t = (el.type || 'text').toLowerCase();
            if (t === 'checkbox' || t === 'radio' || t === 'submit' || t === 'button' || t === 'file' || t === 'search') return t === 'search' ? 'searchbox' : t;
            return 'textbox';
          }
          if (tag === 'img') return el.getAttribute('alt') ? 'img' : 'presentation';
          return tag;
        };
        const nameOf = (el) => (el.getAttribute('aria-label') || el.getAttribute('alt') || el.getAttribute('title') || el.getAttribute('placeholder') || el.innerText || el.value || el.getAttribute('name') || el.id || '').trim().replace(/\s+/g, ' ').slice(0, 120);
        const all = [...document.querySelectorAll('a,button,input,select,textarea,summary,[role],h1,h2,h3,h4,h5,h6,img,nav,main,form,label')]
          .filter(isVisible).slice(0, 140);
        const depthOf = (el) => {
          let d = 0;
          let p = el.parentElement;
          while (p && p !== document.body) { d++; p = p.parentElement; }
          return Math.min(d, 12);
        };
        const tree = [];
        const lines = [];
        let interactiveCount = 0;
        for (const el of all) {
          const interactive = isInteractive(el);
          if (interactive && interactiveCount >= 80) continue;
          const ref = interactive ? assignRef(el) : '';
          if (interactive) interactiveCount++;
          const role = roleOf(el);
          const name = nameOf(el);
          const depth = depthOf(el);
          tree.push({ ref, role, name, depth, selector: sel(el), tag: el.tagName.toLowerCase() });
          lines.push('  '.repeat(depth) + role + (name ? ' "' + name + '"' : '') + (ref ? ' [' + ref + ']' : ''));
        }
        const refs = [];
        for (const el of all) {
          if (!isInteractive(el) || !el.__lazycoderRef) continue;
          refs.push({ ref: el.__lazycoderRef, selector: sel(el), tag: el.tagName.toLowerCase(), role: roleOf(el), text: nameOf(el), value: el.value || '', checked: !!el.checked, href: el.href || '' });
        }
        return JSON.stringify({
          url: location.href,
          title: document.title,
          text: document.body ? document.body.innerText.slice(0, 4000) : '',
          tree,
          treeText: lines.join('\n').slice(0, 12000),
          refs
        });
      })())JS");
      QVariant raw;
      if (runJs(web, snapshotScript, raw)) {
        if (alive.isNull())
          return ToolResult{false, QStringLiteral("Preview was closed during the snapshot.")};
        const QJsonObject parsed = QJsonDocument::fromJson(raw.toString().toUtf8()).object();
        QHash<QString, QString> refs;
        const QJsonArray refArray = parsed.value(QStringLiteral("refs")).toArray();
        for (const QJsonValue &value : refArray) {
          const QJsonObject ref = value.toObject();
          refs.insert(ref.value(QStringLiteral("ref")).toString(),
                      ref.value(QStringLiteral("selector")).toString());
        }
        agentPreviewRefs_.insert(tabKeyFor(index), refs);
        QJsonArray consoleLines;
        const QStringList log = preview_->consoleLogAt(index);
        for (int i = qMax(0, log.size() - 30); i < log.size(); ++i) consoleLines.append(log.at(i));
        return jsonResult(QJsonObject{{QStringLiteral("url"), parsed.value(QStringLiteral("url"))},
                                      {QStringLiteral("title"), parsed.value(QStringLiteral("title"))},
                                      {QStringLiteral("text"), parsed.value(QStringLiteral("text"))},
                                      {QStringLiteral("tree"), parsed.value(QStringLiteral("tree"))},
                                      {QStringLiteral("treeText"), parsed.value(QStringLiteral("treeText"))},
                                      {QStringLiteral("refs"), refArray},
                                      {QStringLiteral("console"), consoleLines},
                                      {QStringLiteral("loading"), preview_->isLoadingAt(index)}});
      }
    }
#endif
    // Re-resolve canonically before reading: never follow a symlink out
    // of the workspace into model-visible text.
    const QString safeTarget = workspaceRoot.isEmpty()
        ? QString()
        : ToolRegistry::resolveInside(workspaceRoot, target);
    const QFileInfo info(safeTarget);
    if (!safeTarget.isEmpty() && info.isFile()) {
      QFile file(safeTarget);
      if (file.open(QIODevice::ReadOnly)) {
        out[QStringLiteral("text")] = QString::fromUtf8(file.readAll()).left(4000);
      } else {
        out[QStringLiteral("text")] = QString();
      }
    } else {
      out[QStringLiteral("text")] = QString();
      out[QStringLiteral("note")] = QStringLiteral(
          "Remote pages open in the system browser in this build; no DOM snapshot is available.");
    }
    return jsonResult(out);
  }

  if (name == QStringLiteral("preview_close")) {
    const QString tabId = arguments.value(QStringLiteral("tabId")).toString();
    if (tabId == QStringLiteral("agent")) {
      QVector<int> indices = agentPreviewTabs_.values();
      std::sort(indices.begin(), indices.end(), std::greater<int>());
      for (int index : indices) preview_->closeTabAt(index);
      agentPreviewTabs_.clear();
      agentPreviewRefs_.clear();
      return ToolResult{true, QStringLiteral("Closed all agent tabs."), {}};
    }
    if (tabId == QStringLiteral("all")) {
      while (preview_->tabCount() > 1) preview_->closeTabAt(0);
      preview_->closeTabAt(0); // reset the sole remaining tab (frees its web view)
      agentPreviewTabs_.clear();
      agentPreviewRefs_.clear();
      return ToolResult{true, QStringLiteral("Closed all tabs."), {}};
    }
    const int index = resolveIndex(tabId);
    if (index < 0) return ToolResult{false, QStringLiteral("No preview tab with id ") + tabId, {}};
    const QString closedId = agentIdForIndex(index);
    if (!closedId.isEmpty()) agentPreviewTabs_.remove(closedId);
    // closeTabAt emits tabClosed, whose handler decrements indices above
    // the closed one and clears snapshot refs — calling fixIndices here
    // as well would decrement twice.
    preview_->closeTabAt(index);
    return ToolResult{true, QStringLiteral("Closed tab."), {}};
  }

#ifdef LAZYCODER_WEBENGINE
  if (name == QStringLiteral("preview_evaluate")) {
    const QString expression = arguments.value(QStringLiteral("expression")).toString();
    if (expression.trimmed().isEmpty())
      return ToolResult{false, QStringLiteral("preview_evaluate requires an expression"), {}};
    if (!approvePreviewAction(sessionId, QStringLiteral("evaluate"),
                              QStringLiteral("Allow the agent to run JavaScript?"),
                              QStringLiteral("The agent wants to evaluate JavaScript in the preview tab. "
                                             "Page content is untrusted and page code may act on your behalf.")))
      return ToolResult{false, QStringLiteral("The user declined JavaScript evaluation."), {}};
    const int index = resolveIndex(arguments.value(QStringLiteral("tabId")).toString());
    if (index < 0) return ToolResult{false, QStringLiteral("No preview tab with id ") + arguments.value(QStringLiteral("tabId")).toString(), {}};
    auto *web = preview_->webViewAt(index);
    if (!web) return ToolResult{false, QStringLiteral("That tab is not a web page (local file preview)."), {}};
    const bool simpleExpr = !expression.contains(QLatin1Char(';')) && !expression.contains(QLatin1Char('\n'));
    const QString script = simpleExpr
        ? QStringLiteral("(() => { try { const __r = (%1); return JSON.stringify({ok:true,value:__r===undefined?null:__r}); } catch (e) { return JSON.stringify({ok:false,error:String(e && e.message || e)}); } })()")
              .arg(expression)
        : QStringLiteral("(async () => { try { const __r = await (async () => { %1 })(); return JSON.stringify({ok:true,value:__r===undefined?null:__r}); } catch (e) { return JSON.stringify({ok:false,error:String(e && e.message || e)}); } })()")
              .arg(expression);
    QVariant raw;
    if (!runJs(web, script, raw))
      return ToolResult{false, QStringLiteral("JavaScript evaluation timed out."), {}};
    if (alive.isNull())
      return ToolResult{false, QStringLiteral("Preview was closed during evaluation.")};
    const QJsonObject parsed = QJsonDocument::fromJson(raw.toString().toUtf8()).object();
    if (!parsed.value(QStringLiteral("ok")).toBool()) {
      QStringList consoleTail;
      const QStringList log = preview_->consoleLogAt(index);
      for (int i = qMax(0, log.size() - 10); i < log.size(); ++i) consoleTail.append(log.at(i));
      return ToolResult{false,
                        QStringLiteral("JS error: %1\n%2")
                            .arg(parsed.value(QStringLiteral("error")).toString(),
                                 consoleTail.join(QLatin1Char('\n'))),
                        {}};
    }
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), agentIdForIndex(index)},
                                  {QStringLiteral("result"), parsed.value(QStringLiteral("value"))}});
  }

  if (name == QStringLiteral("preview_act")) {
    const QString action = arguments.value(QStringLiteral("action")).toString();
    const int index = resolveIndex(arguments.value(QStringLiteral("tabId")).toString());
    if (index < 0) return ToolResult{false, QStringLiteral("No preview tab with id ") + arguments.value(QStringLiteral("tabId")).toString(), {}};
    auto *web = preview_->webViewAt(index);
    if (!web) return ToolResult{false, QStringLiteral("That tab is not a web page (local file preview)."), {}};
    // runJs/settle spin nested event loops: the user can close the tab
    // (destroying the view) while they run. Guard every later deref.
    const QPointer<QWebEngineView> guardedWeb = web;

    QString selector = arguments.value(QStringLiteral("selector")).toString().trimmed();
    const QString ref = arguments.value(QStringLiteral("ref")).toString().trimmed();
    if (selector.isEmpty() && !ref.isEmpty())
      selector = agentPreviewRefs_.value(tabKeyFor(index)).value(ref);
    if (selector.isEmpty() && action != QStringLiteral("scroll"))
      return ToolResult{false, QStringLiteral("preview_act needs a ref from preview_snapshot or a selector."), {}};

    const QString sel = jsLiteral(selector);
    if (action == QStringLiteral("click")) {
      const QString preScript = QStringLiteral(R"JS((() => {
        const el = document.querySelector(%1);
        if (!el) return JSON.stringify({ok:true});
        const a = el.closest('a');
        const ownerForm = el.form || el.closest('form');
        const tag = el.tagName.toLowerCase();
        const type = (el.getAttribute('type') || '').toLowerCase();
        const isSubmit = !!ownerForm && ((tag === 'button' && !type) || type === 'submit' || (tag === 'input' && type === 'submit'));
        const href = a ? a.href : '';
        const formAction = ownerForm ? ownerForm.action : '';
        return JSON.stringify({ok:true, isSubmit, href, formAction});
      })())JS").arg(sel);
      QVariant preRaw;
      if (runJs(web, preScript, preRaw)) {
        const QJsonObject pre = QJsonDocument::fromJson(preRaw.toString().toUtf8()).object();
        const QString href = pre.value(QStringLiteral("href")).toString();
        const QString formAction = pre.value(QStringLiteral("formAction")).toString();
        const auto checkLinkUrl = [&](const QString &raw, const QString &label) -> ToolResult {
          const QUrl url(raw);
          const QString scheme = url.scheme().toLower();
          if (scheme == QStringLiteral("http") || scheme == QStringLiteral("https")) {
            if (!approvePreviewOrigin(sessionId, raw, workspaceRoot))
              return ToolResult{false, QStringLiteral("The user declined to let the agent visit %1.").arg(raw), {}};
            return ToolResult{true, {}, {}};
          }
          if (scheme == QStringLiteral("file")) {
            const QString inside = workspaceRoot.isEmpty() ? QString()
                : ToolRegistry::resolveInside(workspaceRoot, url.toLocalFile());
            if (inside.isEmpty())
              return ToolResult{false, QStringLiteral("The link points outside the workspace; agent file access is blocked."), {}};
            return ToolResult{true, {}, {}};
          }
          if (scheme == QStringLiteral("javascript")) {
            if (!approvePreviewAction(sessionId, QStringLiteral("evaluate"),
                                      QStringLiteral("Allow the agent to run JavaScript?"),
                                      QStringLiteral("The agent's browser wants to follow a javascript: %1. Page scripts may act on your behalf.").arg(label)))
              return ToolResult{false, QStringLiteral("The user declined JavaScript execution."), {}};
            return ToolResult{true, {}, {}};
          }
          if (scheme.isEmpty() || raw.startsWith(QLatin1Char('#')))
            return ToolResult{true, {}, {}};
          return ToolResult{false, QStringLiteral("Unsupported link scheme: ") + scheme, {}};
        };
        if (pre.value(QStringLiteral("isSubmit")).toBool(false)) {
          if (!formAction.isEmpty()) {
            const ToolResult actionCheck = checkLinkUrl(formAction, QStringLiteral("form action"));
            if (!actionCheck.ok) return actionCheck;
          }
          if (!approvePreviewAction(sessionId, QStringLiteral("submit"),
                                    QStringLiteral("Allow the agent to submit a form?"),
                                    QStringLiteral("The agent's browser wants to submit a form%1.")
                                        .arg(formAction.isEmpty() ? QString() : QStringLiteral(" to ") + formAction)))
            return ToolResult{false, QStringLiteral("The user declined the form submission."), {}};
        }
        if (!href.isEmpty()) {
          const ToolResult linkCheck = checkLinkUrl(href, QStringLiteral("link"));
          if (!linkCheck.ok) return linkCheck;
        }
      }
    }
    QString script;
    if (action == QStringLiteral("click")) {
      script = QStringLiteral("(() => { const el = document.querySelector(%1); if (!el) return JSON.stringify({ok:false,error:'element not found'}); el.scrollIntoView({block:'center'}); el.click(); return JSON.stringify({ok:true}); })()").arg(sel);
    } else if (action == QStringLiteral("hover")) {
      script = QStringLiteral("(() => { const el = document.querySelector(%1); if (!el) return JSON.stringify({ok:false,error:'element not found'}); for (const t of ['mouseover','mouseenter','mousemove']) el.dispatchEvent(new MouseEvent(t,{bubbles:true})); return JSON.stringify({ok:true}); })()").arg(sel);
    } else if (action == QStringLiteral("type")) {
      const bool clear = arguments.value(QStringLiteral("clear")).toBool(false);
      const QString text = arguments.value(QStringLiteral("text")).toString();
      script = QStringLiteral(R"JS((() => { const el = document.querySelector(%1); if (!el) return JSON.stringify({ok:false,error:'element not found'}); el.focus(); %2 const v = %3; try { Object.getOwnPropertyDescriptor(Object.getPrototypeOf(el).constructor.prototype,'value')?.set?.call(el, v); } catch(e) {} if (el.value !== v) el.value = v; el.dispatchEvent(new Event('input',{bubbles:true})); el.dispatchEvent(new Event('change',{bubbles:true})); return JSON.stringify({ok:true}); })())JS")
                   .arg(sel, clear ? QStringLiteral("el.value = '';") : QString(), jsLiteral(text));
    } else if (action == QStringLiteral("select")) {
      const QString value = arguments.value(QStringLiteral("value")).toString();
      script = QStringLiteral(R"JS((() => { const el = document.querySelector(%1); if (!el) return JSON.stringify({ok:false,error:'element not found'}); const want = %2; let found = -1; for (let i = 0; i < el.options.length; i++) { if (el.options[i].value === want || el.options[i].text.trim() === want) { found = i; break; } } if (found < 0) return JSON.stringify({ok:false,error:'option not found'}); el.selectedIndex = found; el.dispatchEvent(new Event('input',{bubbles:true})); el.dispatchEvent(new Event('change',{bubbles:true})); return JSON.stringify({ok:true}); })())JS")
                   .arg(sel, jsLiteral(value));
    } else if (action == QStringLiteral("press")) {
      const QString key = arguments.value(QStringLiteral("key")).toString(QStringLiteral("Enter"));
      script = QStringLiteral(R"JS((() => { const el = document.querySelector(%1) || document.activeElement; if (!el) return JSON.stringify({ok:false,error:'no target'}); const opts = {key:%2,bubbles:true,cancelable:true}; el.dispatchEvent(new KeyboardEvent('keydown',opts)); el.dispatchEvent(new KeyboardEvent('keypress',opts)); el.dispatchEvent(new KeyboardEvent('keyup',opts)); return JSON.stringify({ok:true}); })())JS")
                   .arg(sel, jsLiteral(key));
    } else if (action == QStringLiteral("scroll")) {
      const double dx = arguments.value(QStringLiteral("deltaX")).toDouble();
      const double dy = arguments.value(QStringLiteral("deltaY")).toDouble();
      script = selector.isEmpty()
          ? QStringLiteral("(() => { window.scrollBy(%1, %2); return JSON.stringify({ok:true}); })()")
                .arg(QString::number(dx), QString::number(dy))
          : QStringLiteral("(() => { const el = document.querySelector(%1); if (!el) return JSON.stringify({ok:false,error:'element not found'}); el.scrollIntoView({block:'center'}); return JSON.stringify({ok:true}); })()")
                .arg(sel);
    } else {
      return ToolResult{false, QStringLiteral("Unknown preview_act action: ") + action, {}};
    }

    QVariant raw;
    if (!runJs(web, script, raw))
      return ToolResult{false, QStringLiteral("Browser action timed out."), {}};
    if (guardedWeb.isNull())
      return ToolResult{false, QStringLiteral("Preview tab was closed during the action."), {}};
    settle(350);
    if (guardedWeb.isNull())
      return ToolResult{false, QStringLiteral("Preview tab was closed during the action."), {}};
    const QJsonObject parsed = QJsonDocument::fromJson(raw.toString().toUtf8()).object();
    if (!parsed.value(QStringLiteral("ok")).toBool())
      return ToolResult{false, QStringLiteral("preview_act failed: ") + parsed.value(QStringLiteral("error")).toString(), {}};
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), agentIdForIndex(index)},
                                  {QStringLiteral("action"), action},
                                  {QStringLiteral("url"), guardedWeb->url().toString()},
                                  {QStringLiteral("title"), guardedWeb->title()}});
  }

  if (name == QStringLiteral("preview_screenshot")) {
    const int index = resolveIndex(arguments.value(QStringLiteral("tabId")).toString());
    if (index < 0)
      return ToolResult{false, QStringLiteral("No preview tab with id ") + arguments.value(QStringLiteral("tabId")).toString(), {}};
    auto *web = preview_->webViewAt(index);
    if (!web) return ToolResult{false, QStringLiteral("That tab is not a web page (local file preview)."), {}};
    if (preview_->activeTabIndex() != index) preview_->selectTabAt(index);
    const bool fullPage = arguments.value(QStringLiteral("fullPage")).toBool(false);
    int restoreHeight = -1;
    if (fullPage) {
      QVariant rawHeight;
      if (runJs(web, QStringLiteral("JSON.stringify({h: Math.max(document.documentElement.scrollHeight, document.body ? document.body.scrollHeight : 0)})"), rawHeight)) {
        const QJsonObject dims = QJsonDocument::fromJson(rawHeight.toString().toUtf8()).object();
        const int scrollHeight = qBound(1, dims.value(QStringLiteral("h")).toInt(), 8000);
        if (scrollHeight > web->height()) {
          restoreHeight = web->height();
          web->setFixedHeight(scrollHeight);
          settle(200);
        }
      }
    }
    settle(80);
    QPixmap pixmap = web->grab();
    if (restoreHeight > 0) {
      web->setMinimumHeight(0);
      web->setMaximumHeight(QWIDGETSIZE_MAX);
      web->updateGeometry();
    }
    if (pixmap.isNull()) return ToolResult{false, QStringLiteral("Could not capture a screenshot of the tab."), {}};
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
        + QStringLiteral("/screenshots");
    QDir().mkpath(dir);
    const QString file = dir + QLatin1Char('/') + QUuid::createUuid().toString(QUuid::WithoutBraces)
        + QStringLiteral(".png");
    if (!pixmap.save(file, "PNG"))
      return ToolResult{false, QStringLiteral("Could not save the screenshot to ") + file, {}};
    QFile saved(file);
    QByteArray png;
    if (saved.open(QIODevice::ReadOnly)) png = saved.readAll();
    if (png.isEmpty()) return ToolResult{false, QStringLiteral("The screenshot file was empty."), {}};
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), agentIdForIndex(index)},
                                  {QStringLiteral("url"), web->url().toString()},
                                  {QStringLiteral("title"), web->title()},
                                  {QStringLiteral("screenshotPath"), file},
                                  {QStringLiteral("width"), pixmap.width()},
                                  {QStringLiteral("height"), pixmap.height()},
                                  {QStringLiteral("fullPage"), fullPage}},
                      png, QStringLiteral("image/png"));
  }

  if (name == QStringLiteral("preview_console")) {
    const int index = resolveIndex(arguments.value(QStringLiteral("tabId")).toString());
    if (index < 0)
      return ToolResult{false, QStringLiteral("No preview tab with id ") + arguments.value(QStringLiteral("tabId")).toString(), {}};
    const int limit = qBound(1, arguments.value(QStringLiteral("limit")).toInt(50), 200);
    const QStringList log = preview_->consoleLogAt(index);
    QJsonArray lines;
    for (int i = qMax(0, log.size() - limit); i < log.size(); ++i) lines.append(log.at(i));
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), agentIdForIndex(index)},
                                  {QStringLiteral("url"), preview_->tabTargetAt(index)},
                                  {QStringLiteral("count"), lines.size()},
                                  {QStringLiteral("log"), lines}});
  }

  if (name == QStringLiteral("preview_network")) {
    const int index = resolveIndex(arguments.value(QStringLiteral("tabId")).toString());
    if (index < 0)
      return ToolResult{false, QStringLiteral("No preview tab with id ") + arguments.value(QStringLiteral("tabId")).toString(), {}};
    const QJsonArray entries = preview_->networkLogAt(index);
    QJsonArray failed;
    QJsonArray requests;
    int total = 0;
    for (const QJsonValue &value : entries) {
      const QJsonObject entry = value.toObject();
      ++total;
      const int status = entry.value(QStringLiteral("status")).toInt(0);
      const bool ok = entry.value(QStringLiteral("ok")).toBool(true);
      const bool isFailed = !ok || status >= 400 || !entry.value(QStringLiteral("error")).toString().isEmpty();
      if (isFailed) failed.append(entry);
      if (requests.size() < 100) requests.append(entry);
    }
    QStringList errors;
    const QStringList log = preview_->consoleLogAt(index);
    for (const QString &line : log) {
      if (line.startsWith(QStringLiteral("[error]"))) errors.append(line);
    }
    QJsonArray errorArray;
    for (const QString &line : errors) errorArray.append(line);
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), agentIdForIndex(index)},
                                  {QStringLiteral("url"), preview_->tabTargetAt(index)},
                                  {QStringLiteral("count"), total},
                                  {QStringLiteral("requests"), requests},
                                  {QStringLiteral("failedRequests"), failed},
                                  {QStringLiteral("errors"), errorArray}});
  }

  if (name == QStringLiteral("preview_wait")) {
    const int index = resolveIndex(arguments.value(QStringLiteral("tabId")).toString());
    if (index < 0)
      return ToolResult{false, QStringLiteral("No preview tab with id ") + arguments.value(QStringLiteral("tabId")).toString(), {}};
    auto *web = preview_->webViewAt(index);
    if (!web) return ToolResult{false, QStringLiteral("That tab is not a web page (local file preview)."), {}};
    const QPointer<QWebEngineView> guardedWeb = web;
    const QString condition = arguments.value(QStringLiteral("condition")).toString(
        arguments.value(QStringLiteral("selector")).toString().isEmpty() ? QStringLiteral("load")
                                                                         : QStringLiteral("element"));
    const QString rawSelector = arguments.value(QStringLiteral("selector")).toString().trimmed();
    const QString ref = arguments.value(QStringLiteral("ref")).toString().trimmed();
    QString selector = rawSelector;
    if (selector.isEmpty() && !ref.isEmpty())
      selector = agentPreviewRefs_.value(tabKeyFor(index)).value(ref);
    const int timeout = qBound(100, arguments.value(QStringLiteral("timeout")).toInt(10000), 60000);
    if (condition != QStringLiteral("load") && condition != QStringLiteral("element"))
      return ToolResult{false, QStringLiteral("preview_wait condition must be 'load' or 'element'."), {}};
    if (condition == QStringLiteral("element") && selector.isEmpty())
      return ToolResult{false, QStringLiteral("preview_wait element requires a selector or ref."), {}};
    QElapsedTimer timer;
    timer.start();
    bool satisfied = false;
    while (timer.elapsed() < timeout) {
      if (alive.isNull() || guardedWeb.isNull()) break;
      if (condition == QStringLiteral("load")) {
        satisfied = !preview_->isLoadingAt(index);
      } else {
        QVariant value;
        const QString script = QStringLiteral("JSON.stringify({found: !!document.querySelector(%1)})")
                                   .arg(jsLiteral(selector));
        if (runJs(web, script, value)) {
          satisfied = QJsonDocument::fromJson(value.toString().toUtf8()).object()
                          .value(QStringLiteral("found")).toBool(false);
        }
      }
      if (satisfied) break;
      settle(100);
    }
    if (alive.isNull() || guardedWeb.isNull())
      return ToolResult{false, QStringLiteral("Preview tab was closed while waiting."), {}};
    if (!satisfied)
      return ToolResult{false,
                        QStringLiteral("preview_wait timed out waiting for %1 after %2 ms.")
                            .arg(condition, QString::number(timer.elapsed())),
                        {}};
    settle(150);
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), agentIdForIndex(index)},
                                  {QStringLiteral("condition"), condition},
                                  {QStringLiteral("elapsedMs"), double(timer.elapsed())},
                                  {QStringLiteral("url"), guardedWeb->url().toString()},
                                  {QStringLiteral("title"), guardedWeb->title()}});
  }

  if (name == QStringLiteral("preview_scroll")) {
    const int index = resolveIndex(arguments.value(QStringLiteral("tabId")).toString());
    if (index < 0)
      return ToolResult{false, QStringLiteral("No preview tab with id ") + arguments.value(QStringLiteral("tabId")).toString(), {}};
    auto *web = preview_->webViewAt(index);
    if (!web) return ToolResult{false, QStringLiteral("That tab is not a web page (local file preview)."), {}};
    const QPointer<QWebEngineView> guardedWeb = web;
    QString selector = arguments.value(QStringLiteral("selector")).toString().trimmed();
    const QString ref = arguments.value(QStringLiteral("ref")).toString().trimmed();
    if (selector.isEmpty() && !ref.isEmpty())
      selector = agentPreviewRefs_.value(tabKeyFor(index)).value(ref);
    const double dx = arguments.value(QStringLiteral("deltaX")).toDouble(0);
    const double dy = arguments.value(QStringLiteral("deltaY")).toDouble(0);
    const QString to = arguments.value(QStringLiteral("to")).toString().toLower();
    QString script;
    if (!selector.isEmpty()) {
      script = QStringLiteral("(() => { const el = document.querySelector(%1); if (!el) return JSON.stringify({ok:false,error:'element not found'}); el.scrollIntoView({block:'center', inline:'nearest'}); return JSON.stringify({ok:true}); })()")
                   .arg(jsLiteral(selector));
    } else if (to == QStringLiteral("top")) {
      script = QStringLiteral("(() => { window.scrollTo(0, 0); return JSON.stringify({ok:true}); })()");
    } else if (to == QStringLiteral("bottom")) {
      script = QStringLiteral("(() => { window.scrollTo(0, Math.max(document.documentElement.scrollHeight, document.body ? document.body.scrollHeight : 0)); return JSON.stringify({ok:true}); })()");
    } else {
      script = QStringLiteral("(() => { window.scrollBy(%1, %2); return JSON.stringify({ok:true}); })()")
                   .arg(QString::number(dx), QString::number(dy));
    }
    QVariant raw;
    if (!runJs(web, script, raw))
      return ToolResult{false, QStringLiteral("Browser scroll timed out."), {}};
    if (guardedWeb.isNull())
      return ToolResult{false, QStringLiteral("Preview tab was closed during scroll."), {}};
    settle(100);
    const QJsonObject parsed = QJsonDocument::fromJson(raw.toString().toUtf8()).object();
    if (!parsed.value(QStringLiteral("ok")).toBool())
      return ToolResult{false, QStringLiteral("preview_scroll failed: ") + parsed.value(QStringLiteral("error")).toString(), {}};
    QVariant posRaw;
    QJsonObject pos;
    if (runJs(guardedWeb, QStringLiteral("JSON.stringify({x: window.scrollX, y: window.scrollY, scrollHeight: Math.max(document.documentElement.scrollHeight, document.body ? document.body.scrollHeight : 0), innerHeight: window.innerHeight})"), posRaw))
      pos = QJsonDocument::fromJson(posRaw.toString().toUtf8()).object();
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), agentIdForIndex(index)},
                                  {QStringLiteral("url"), guardedWeb->url().toString()},
                                  {QStringLiteral("scrollX"), pos.value(QStringLiteral("x"))},
                                  {QStringLiteral("scrollY"), pos.value(QStringLiteral("y"))},
                                  {QStringLiteral("scrollHeight"), pos.value(QStringLiteral("scrollHeight"))},
                                  {QStringLiteral("innerHeight"), pos.value(QStringLiteral("innerHeight"))}});
  }

  if (name == QStringLiteral("preview_key")) {
    const int index = resolveIndex(arguments.value(QStringLiteral("tabId")).toString());
    if (index < 0)
      return ToolResult{false, QStringLiteral("No preview tab with id ") + arguments.value(QStringLiteral("tabId")).toString(), {}};
    auto *web = preview_->webViewAt(index);
    if (!web) return ToolResult{false, QStringLiteral("That tab is not a web page (local file preview)."), {}};
    const QPointer<QWebEngineView> guardedWeb = web;
    QString selector = arguments.value(QStringLiteral("selector")).toString().trimmed();
    const QString ref = arguments.value(QStringLiteral("ref")).toString().trimmed();
    if (selector.isEmpty() && !ref.isEmpty())
      selector = agentPreviewRefs_.value(tabKeyFor(index)).value(ref);
    const QString key = arguments.value(QStringLiteral("key")).toString(QStringLiteral("Enter"));
    const bool ctrl = arguments.value(QStringLiteral("ctrl")).toBool(false);
    const bool shift = arguments.value(QStringLiteral("shift")).toBool(false);
    const bool alt = arguments.value(QStringLiteral("alt")).toBool(false);
    const bool meta = arguments.value(QStringLiteral("meta")).toBool(false);
    const QString text = arguments.value(QStringLiteral("text")).toString();
    const QString targetExpr = selector.isEmpty() ? QStringLiteral("(document.activeElement || document.body)")
                                                  : QStringLiteral("document.querySelector(%1)").arg(jsLiteral(selector));
    const QString script = QStringLiteral(R"JS((() => {
      const el = %1;
      if (!el) return JSON.stringify({ok:false,error:'no target'});
      if (el.focus) el.focus();
      const opts = {key:%2, bubbles:true, cancelable:true, ctrlKey:%3, shiftKey:%4, altKey:%5, metaKey:%6};
      el.dispatchEvent(new KeyboardEvent('keydown', opts));
      if (%2.length === 1) el.dispatchEvent(new KeyboardEvent('keypress', Object.assign({}, opts, {charCode:%2.charCodeAt(0), keyCode:%2.charCodeAt(0)})));
      const insertText = %7;
      if (insertText) {
        try {
          if (el.isContentEditable) {
            document.execCommand('insertText', false, insertText);
          } else if (el.tagName === 'INPUT' || el.tagName === 'TEXTAREA') {
            const next = (el.value || '') + insertText;
            let desc = Object.getOwnPropertyDescriptor(Object.getPrototypeOf(el), 'value');
            if (!desc) desc = Object.getOwnPropertyDescriptor(Object.getPrototypeOf(Object.getPrototypeOf(el)), 'value');
            if (desc && desc.set) desc.set.call(el, next); else el.value = next;
            el.dispatchEvent(new Event('input', {bubbles:true}));
            el.dispatchEvent(new Event('change', {bubbles:true}));
          }
        } catch (_) {}
      }
      el.dispatchEvent(new KeyboardEvent('keyup', opts));
      return JSON.stringify({ok:true, tag: el.tagName.toLowerCase(), key:%2});
    })())JS").arg(targetExpr, jsLiteral(key),
                    ctrl ? QStringLiteral("true") : QStringLiteral("false"),
                    shift ? QStringLiteral("true") : QStringLiteral("false"),
                    alt ? QStringLiteral("true") : QStringLiteral("false"),
                    meta ? QStringLiteral("true") : QStringLiteral("false"),
                    jsLiteral(text));
    QVariant raw;
    if (!runJs(web, script, raw))
      return ToolResult{false, QStringLiteral("Browser key press timed out."), {}};
    if (guardedWeb.isNull())
      return ToolResult{false, QStringLiteral("Preview tab was closed during key press."), {}};
    settle(120);
    const QJsonObject parsed = QJsonDocument::fromJson(raw.toString().toUtf8()).object();
    if (!parsed.value(QStringLiteral("ok")).toBool())
      return ToolResult{false, QStringLiteral("preview_key failed: ") + parsed.value(QStringLiteral("error")).toString(), {}};
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), agentIdForIndex(index)},
                                  {QStringLiteral("url"), guardedWeb->url().toString()},
                                  {QStringLiteral("key"), parsed.value(QStringLiteral("key"))},
                                  {QStringLiteral("target"), parsed.value(QStringLiteral("tag"))}});
  }

  if (name == QStringLiteral("preview_select")) {
    const int index = resolveIndex(arguments.value(QStringLiteral("tabId")).toString());
    if (index < 0)
      return ToolResult{false, QStringLiteral("No preview tab with id ") + arguments.value(QStringLiteral("tabId")).toString(), {}};
    auto *web = preview_->webViewAt(index);
    if (!web) return ToolResult{false, QStringLiteral("That tab is not a web page (local file preview)."), {}};
    const QPointer<QWebEngineView> guardedWeb = web;
    QString selector = arguments.value(QStringLiteral("selector")).toString().trimmed();
    const QString ref = arguments.value(QStringLiteral("ref")).toString().trimmed();
    if (selector.isEmpty() && !ref.isEmpty())
      selector = agentPreviewRefs_.value(tabKeyFor(index)).value(ref);
    if (selector.isEmpty())
      return ToolResult{false, QStringLiteral("preview_select requires a selector or ref."), {}};
    const QString value = arguments.value(QStringLiteral("value")).toString(
        arguments.value(QStringLiteral("label")).toString());
    const QString script = QStringLiteral(R"JS((() => {
      const el = document.querySelector(%1);
      if (!el) return JSON.stringify({ok:false,error:'element not found'});
      if (el.tagName.toLowerCase() !== 'select') return JSON.stringify({ok:false,error:'element is not a select'});
      const want = %2;
      let found = -1;
      for (let i = 0; i < el.options.length; i++) {
        if (el.options[i].value === want || el.options[i].text.trim() === want) { found = i; break; }
      }
      if (found < 0) return JSON.stringify({ok:false,error:'option not found'});
      el.selectedIndex = found;
      el.dispatchEvent(new Event('input', {bubbles:true}));
      el.dispatchEvent(new Event('change', {bubbles:true}));
      return JSON.stringify({ok:true, value: el.options[found].value, label: el.options[found].text});
    })())JS").arg(jsLiteral(selector), jsLiteral(value));
    QVariant raw;
    if (!runJs(web, script, raw))
      return ToolResult{false, QStringLiteral("Browser select timed out."), {}};
    if (guardedWeb.isNull())
      return ToolResult{false, QStringLiteral("Preview tab was closed during select."), {}};
    settle(120);
    const QJsonObject parsed = QJsonDocument::fromJson(raw.toString().toUtf8()).object();
    if (!parsed.value(QStringLiteral("ok")).toBool())
      return ToolResult{false, QStringLiteral("preview_select failed: ") + parsed.value(QStringLiteral("error")).toString(), {}};
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), agentIdForIndex(index)},
                                  {QStringLiteral("url"), guardedWeb->url().toString()},
                                  {QStringLiteral("value"), parsed.value(QStringLiteral("value"))},
                                  {QStringLiteral("label"), parsed.value(QStringLiteral("label"))}});
  }

  if (name == QStringLiteral("preview_viewport")) {
    const int index = resolveIndex(arguments.value(QStringLiteral("tabId")).toString());
    if (index < 0)
      return ToolResult{false, QStringLiteral("No preview tab with id ") + arguments.value(QStringLiteral("tabId")).toString(), {}};
    auto *web = preview_->webViewAt(index);
    if (!web) return ToolResult{false, QStringLiteral("That tab is not a web page (local file preview)."), {}};
    const int width = arguments.value(QStringLiteral("width")).toInt(0);
    const int height = arguments.value(QStringLiteral("height")).toInt(0);
    if (width > 0 && height > 0) {
      if (width > 2400 || height > 2400)
        return ToolResult{false, QStringLiteral("preview_viewport sizes are capped at 2400x2400."), {}};
      preview_->setViewportAt(index, width, height);
      settle(150);
    } else if (arguments.value(QStringLiteral("reset")).toBool(false)) {
      preview_->setViewportAt(index, 0, 0);
      settle(100);
    }
    QVariant raw;
    if (!runJs(web, QStringLiteral("JSON.stringify({width: window.innerWidth, height: window.innerHeight, dpr: window.devicePixelRatio || 1})"), raw))
      return ToolResult{false, QStringLiteral("Could not read viewport size."), {}};
    const QJsonObject dims = QJsonDocument::fromJson(raw.toString().toUtf8()).object();
    return jsonResult(QJsonObject{{QStringLiteral("tabId"), agentIdForIndex(index)},
                                  {QStringLiteral("url"), web->url().toString()},
                                  {QStringLiteral("width"), dims.value(QStringLiteral("width"))},
                                  {QStringLiteral("height"), dims.value(QStringLiteral("height"))},
                                  {QStringLiteral("devicePixelRatio"), dims.value(QStringLiteral("dpr"))}});
  }
#else
  if (name == QStringLiteral("preview_act") || name == QStringLiteral("preview_evaluate")) {
    return ToolResult{false,
                      QStringLiteral("Browser interaction (%1) is not available in the native build: "
                                     "there is no embedded web engine. Open the page in the system "
                                     "browser to inspect it.")
                          .arg(name),
                      {}};
  }
#endif
  return ToolResult{false, QStringLiteral("Unknown preview tool: ") + name, {}};
}

void MainWindow::onAssistantStarted(const QString &sessionId, const QString &requestId,
                                    const QString &messageId)
{
  auto it = live_.find(requestId);
  if (it == live_.end()) {
    // Automatic goal rounds (and other loop-initiated turns) start inside
    // AgentLoop, not through MainWindow::startTurn. Without a LiveStream
    // entry every text/tool delta is ignored and the transcript only shows
    // the blank thinking row until the turn finishes, so the turn looks
    // stuck while the model is actually working.
    LiveStream live;
    live.sessionId = sessionId;
    live.requestId = requestId;
    live.messageId = messageId;
    live.startedAt = nowMs();
    live.running = true;
    live_[requestId] = live;
    requestSession_[requestId] = sessionId;
  } else {
    it->messageId = messageId;
  }
  if (auto current = live_.find(requestId); current != live_.end()) {
    current->messageId = messageId;
    if (current->model.isEmpty()) {
      if (const Message *stored = store_->findMessage(sessionId, messageId))
        current->model = stored->extra.value(QStringLiteral("model")).toString().trimmed();
    }
    if (current->model.isEmpty()) current->model = sessionModelFor(settings_);
  }
  for (ThreadView *view : viewsForSession(sessionId)) {
    // A replayed assistantStarted for the same request must not spawn a
    // second live bubble (the first would be orphaned with a running timer).
    if (!view->hasLiveAssistant(requestId)) view->beginAssistant(requestId, messageId);
    if (view == thread_) taskComposer_->setBusy(true);
    else if (sideComposer_) sideComposer_->setBusy(true);
  }
  if (sessionId == activeSessionId_) updateComposerStats();
  if (ChatView *owner = owningChatView(sessionId); owner && owner != activeChatView())
    owner->updatePanelsForSelf();
  refreshSidebar();
}

void MainWindow::onTextDelta(const QString &requestId, const QString &delta)
{
  auto it = live_.find(requestId);
  if (it == live_.end()) return;
  it->content += delta;
  markLiveGenerationStarted(*it, nowMs());
  it->outputChars = liveOutputCharCount(*it);
  it->partsBuffer.append(it->parts, QStringLiteral("text"), delta);
  for (ThreadView *view : viewsForSession(it->sessionId)) view->appendText(requestId, delta);
  if (it->sessionId == activeSessionId_ && liveStatsTimer_ && !liveStatsTimer_->isActive())
    liveStatsTimer_->start();
}

void MainWindow::onReasoningDelta(const QString &requestId, const QString &delta)
{
  auto it = live_.find(requestId);
  if (it == live_.end()) return;
  markLiveGenerationStarted(*it, nowMs());
  it->reasoning += delta;
  it->outputChars = liveOutputCharCount(*it);
  it->partsBuffer.append(it->parts, QStringLiteral("reasoning"), delta);
  for (ThreadView *view : viewsForSession(it->sessionId)) view->appendReasoning(requestId, delta);
  if (it->sessionId == activeSessionId_ && liveStatsTimer_ && !liveStatsTimer_->isActive())
    liveStatsTimer_->start();
}

void MainWindow::onToolStarted(const QString &requestId, const ToolCall &call)
{
  auto it = live_.find(requestId);
  if (it == live_.end()) return;
  const int before = it->runningToolCount();
  it->toolCalls.append(call);
  applyLiveToolTransition(*it, before, it->runningToolCount(), nowMs());
  it->outputChars = liveOutputCharCount(*it);
  it->partsBuffer.flush(it->parts); appendMessageToolPart(it->parts, call.id);
  for (ThreadView *view : viewsForSession(it->sessionId)) view->toolStarted(requestId, call);
  if (it->sessionId == activeSessionId_ && liveStatsTimer_ && !liveStatsTimer_->isActive())
    liveStatsTimer_->start();
}

void MainWindow::onToolFinished(const QString &requestId, const ToolCall &call)
{
  auto it = live_.find(requestId);
  if (it == live_.end()) return;
  const int before = it->runningToolCount();
  for (ToolCall &tool : it->toolCalls) {
    if (tool.id == call.id) { tool = call; break; }
  }
  applyLiveToolTransition(*it, before, it->runningToolCount(), nowMs());
  it->outputChars = liveOutputCharCount(*it);
  for (ThreadView *view : viewsForSession(it->sessionId)) view->toolFinished(requestId, call);
  if (it->sessionId == activeSessionId_ && liveStatsTimer_ && !liveStatsTimer_->isActive())
    liveStatsTimer_->start();
}

void MainWindow::onToolUpdated(const QString &requestId, const ToolCall &call)
{
  auto it = live_.find(requestId);
  if (it == live_.end()) return;
  const int before = it->runningToolCount();
  for (ToolCall &tool : it->toolCalls) {
    if (tool.id == call.id) { tool = call; break; }
  }
  applyLiveToolTransition(*it, before, it->runningToolCount(), nowMs());
  it->outputChars = liveOutputCharCount(*it);
  for (ThreadView *view : viewsForSession(it->sessionId)) view->toolFinished(requestId, call);
  if (it->sessionId == activeSessionId_ && liveStatsTimer_ && !liveStatsTimer_->isActive())
    liveStatsTimer_->start();
}

void MainWindow::onToolOutput(const QString &requestId, const QString &callId, const QString &chunk)
{
  auto it = live_.find(requestId);
  if (it == live_.end()) return;
  bool running = false;
  for (const ToolCall &tool : it->toolCalls) {
    if (tool.id == callId) {
      running = tool.status == QStringLiteral("running");
      break;
    }
  }
  if (!running) return;
  for (ThreadView *view : viewsForSession(it->sessionId)) view->toolOutput(requestId, callId, chunk);
}

void MainWindow::onRetryStatus(const QString &requestId, int attempt, const QString &message, qint64 delayMs)
{
  auto it = live_.find(requestId);
  if (it == live_.end()) return;
  it->partsBuffer.flush(it->parts); appendMessageRetryPart(it->parts, attempt, message, delayMs);
  for (ThreadView *view : viewsForSession(it->sessionId)) view->retryStatus(requestId, attempt, message, delayMs);
}

QString MainWindow::continuePromptFor(const Message &message) const
{
  QString reason;
  if (!message.error.isEmpty()) {
    reason = QStringLiteral(" The previous turn was interrupted: %1.").arg(message.error);
  }
  return QStringLiteral("Continue from where you left off.%1 "
                        "Do not repeat steps that already completed; check the last result before continuing.")
      .arg(reason);
}

// app.js continueMessage: resume with the full context of why the turn stopped.
void MainWindow::continueSession(const QString &sessionId, const Message &message)
{
  if (sessionId.isEmpty() || !agent_ || agent_->isRunning(sessionId)) return;
  const Session *session = store_->find(sessionId);
  if (!session) return;
  startTurn(sessionId, continuePromptFor(message),
            session->mode.isEmpty() ? QStringLiteral("agent") : session->mode, QJsonArray());
}

void MainWindow::onContinueMessage(const Message &message)
{
  continueSession(activeSessionId_, message);
}

// T3 usage-limit recovery. A turn that died on a provider quota keeps the
// reset time from its error text so the composer can offer to resume at the
// reset or snooze the reminder instead of leaving a dead error card.
void MainWindow::noteUsageLimitFailure(const QString &sessionId, const QString &message)
{
  const qint64 now = nowMs();
  const UsageLimitInfo info = parseUsageLimit(message, now);
  if (!info.limited) return;
  UsageRecovery &state = usageRecovery_[sessionId];
  state.message = message;
  state.resetAtMs = info.resetAtMs;
  state.autoResume = false;
  state.snoozed = false;
  updateUsageBar();
  updatePanelsForSession(sessionId);
  if (state.resetAtMs > now) armUsageReset(sessionId, state.resetAtMs);
}

void MainWindow::armUsageReset(const QString &sessionId, qint64 atMs)
{
  const qint64 delay = atMs - nowMs();
  if (delay <= 0) {
    handleUsageReset(sessionId);
    return;
  }
  // One-shot with identity check: a newer failure or a cancelled schedule
  // for the same session simply makes this callback a no-op.
  QTimer::singleShot(int(qMin<qint64>(delay, 24LL * 3600 * 1000)), this, [this, sessionId, atMs] {
    auto it = usageRecovery_.find(sessionId);
    if (it == usageRecovery_.end() || it->resetAtMs != atMs) return;
    if (nowMs() < atMs) { // capped early: the real reset is still ahead
      armUsageReset(sessionId, atMs);
      return;
    }
    handleUsageReset(sessionId);
  });
}

void MainWindow::handleUsageReset(const QString &sessionId)
{
  auto it = usageRecovery_.find(sessionId);
  if (it == usageRecovery_.end()) return;
  const bool resume = it->autoResume;
  if (it->snoozed) it->snoozed = false; // snooze only lasts until the reset
  it->autoResume = false;
  updateUsageBar();
  updatePanelsForSession(sessionId);
  if (resume && !agent_->isRunning(sessionId)) resumeUsageTurn(sessionId);
}

void MainWindow::resumeUsageTurn(const QString &sessionId)
{
  Session *session = store_->find(sessionId);
  if (!session) return;
  const Message *last = nullptr;
  for (const Message &message : session->messages) {
    if (message.isAssistant()) last = &message;
  }
  if (!last) return;
  startTurn(sessionId, continuePromptFor(*last),
            session->mode.isEmpty() ? QStringLiteral("agent") : session->mode, QJsonArray());
}

void MainWindow::updateUsageBar()
{
  if (!usageBar_) return;
  const auto it = usageRecovery_.constFind(activeSessionId_);
  if (it == usageRecovery_.constEnd()) {
    usageBar_->clear();
    return;
  }
  usageBar_->present(it->message, it->resetAtMs, nowMs());
  usageBar_->setAutoResume(it->autoResume);
  usageBar_->setSnoozed(it->snoozed);
}

// app.js openChange: show that file's diff in the context panel.
void MainWindow::openChangePath(const QString &path)
{
  Session *session = store_->find(activeSessionId_);
  if (!session) return;
  // Build the active (non-reverted) changes list for the Review panel.
  QVector<Change> allChanges;
  QHash<QString, Change> latestByPath;
  QStringList order;
  for (const Change &change : session->changes) {
    if (change.reverted) continue;
    if (!latestByPath.contains(change.path)) order.append(change.path);
    latestByPath[change.path] = change;
  }
  for (const QString &p : order) allChanges.append(latestByPath[p]);

  if (allChanges.isEmpty()) {
    toast(QStringLiteral("No active changes to review"), false);
    return;
  }

  // Use the last user message as the "For Turn" label if available.
  QString turnLabel;
  for (int i = session->messages.size() - 1; i >= 0; --i) {
    if (session->messages[i].role == QStringLiteral("user")) {
      turnLabel = session->messages[i].content.simplified();
      break;
    }
  }
  // Collect changes recorded in the last assistant message for "For Turn".
  QVector<Change> turnChanges;
  QSet<QString> turnPaths;
  for (int i = session->messages.size() - 1; i >= 0; --i) {
    if (session->messages[i].role == QStringLiteral("assistant")) {
      const QJsonArray arr = session->messages[i].extra.value(QStringLiteral("changes")).toArray();
      for (const QJsonValue &v : arr) {
        const QString p = v.toObject().value(QStringLiteral("path")).toString();
        if (!p.isEmpty() && latestByPath.contains(p) && !turnPaths.contains(p)) {
          turnPaths.insert(p);
          turnChanges.append(latestByPath[p]);
        }
      }
      break;
    }
  }
  if (!path.isEmpty() && !turnPaths.contains(path)) turnChanges.clear();
  context_->showReview(workspace_.root(), allChanges, turnChanges, turnLabel, path);
}

// app.js undoChanges: revert every live change of the active task.
void MainWindow::undoActiveChanges()
{
  Session *session = store_->find(activeSessionId_);
  if (!session) return;
  QStringList pending;
  for (const Change &change : session->changes) {
    if (!change.reverted) pending.append(change.id);
  }
  if (pending.isEmpty()) {
    toast(QStringLiteral("Nothing to undo"));
    return;
  }
  for (const QString &id : pending) store_->revertChange(session->id, id);
  const QSet<QString> revertedIds(pending.begin(), pending.end());
  for (Message &message : session->messages) {
    QJsonArray embedded = message.extra.value(QStringLiteral("changes")).toArray();
    if (embedded.isEmpty()) continue;
    for (int i = 0; i < embedded.size(); ++i) {
      QJsonObject change = embedded[i].toObject();
      if (revertedIds.contains(change.value(QStringLiteral("id")).toString())) {
        change[QStringLiteral("reverted")] = true;
        embedded[i] = change;
      }
    }
    message.extra[QStringLiteral("changes")] = embedded;
  }
  store_->save();
  refreshTask();
  refreshSidebar();
  toast(QStringLiteral("Reverted %1 file%2").arg(pending.size()).arg(pending.size() == 1 ? QString() : QStringLiteral("s")));
}

void MainWindow::maybePromptTermsAcceptance()
{
  static constexpr int kTermsVersion = 1;
  if (settings_.termsAcceptedVersion >= kTermsVersion) return;
  // Screenshot/test harnesses bypass interactive gates (same rule as the
  // vault startup gate).
  if (qEnvironmentVariableIsSet("LAZYCODER_SCREENSHOT")
      || !qEnvironmentVariable("LAZYCODER_USER_DATA").isEmpty())
    return;

  auto *dialog = new GlassDialog(centralWidget());
  dialog->setTitle(QStringLiteral("Welcome to LazyCode"));
  dialog->setDescription(
      QStringLiteral("Before you continue, please review and accept our Terms & Conditions and "
                     "Privacy Policy. In short: don't abuse the Service — and we do not store "
                     "your prompts or train models on your data."));
  auto *box = new QWidget(dialog);
  auto *boxLayout = new QVBoxLayout(box);
  boxLayout->setContentsMargins(0, 0, 0, 0);
  boxLayout->setSpacing(10);
  auto *links = new QLabel(
      QStringLiteral("Read the <a href=\"https://lazycode.lazyconverter.space/terms\">Terms &amp; "
                     "Conditions</a> and <a href=\"https://lazycode.lazyconverter.space/privacy\">"
                     "Privacy Policy</a> on our website."),
      box);
  links->setOpenExternalLinks(true);
  links->setWordWrap(true);
  links->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
  links->setFont(uiFont(12));
  {
    QPalette palette;
    palette.setColor(QPalette::WindowText, theme().textSecondary);
    links->setPalette(palette);
  }
  boxLayout->addWidget(links);
  auto *agreeRow = new QWidget(box);
  auto *agreeLayout = new QHBoxLayout(agreeRow);
  agreeLayout->setContentsMargins(0, 0, 0, 0);
  agreeLayout->setSpacing(10);
  auto *check = new ToggleSwitch(agreeRow);
  check->setObjectName(QStringLiteral("termsAgreeToggle"));
  check->setAccessibleName(QStringLiteral("I agree to the Terms & Conditions and Privacy Policy."));
  auto *agreeLabel = new QLabel(
      QStringLiteral("I agree to the Terms & Conditions and Privacy Policy."), agreeRow);
  agreeLabel->setFont(uiFont(12));
  agreeLabel->setWordWrap(true);
  {
    QPalette palette;
    palette.setColor(QPalette::WindowText, theme().textSecondary);
    agreeLabel->setPalette(palette);
  }
  agreeLayout->addWidget(check, 0, Qt::AlignTop);
  agreeLayout->addWidget(agreeLabel, 1);
  boxLayout->addWidget(agreeRow);
  dialog->setContentWidget(box);

  auto *decline = new GlassButton(QStringLiteral("Decline"), dialog);
  auto *accept = new GlassButton(QStringLiteral("Agree and continue"), dialog);
  accept->setPrimary(true);
  accept->setEnabled(false);
  connect(check, &QAbstractButton::toggled, accept, &QWidget::setEnabled);
  dialog->setActions({decline, accept});
  dialog->setDismissible(false);
  dialog->setControlled(true);
  connect(dialog, &GlassDialog::openChangeRequested, dialog, &GlassDialog::setOpen);

  bool accepted = false;
  connect(decline, &QAbstractButton::clicked, dialog, [dialog] { dialog->setOpen(false); });
  connect(accept, &QAbstractButton::clicked, dialog, [dialog, &accepted] {
    accepted = true;
    dialog->setOpen(false);
  });

  QEventLoop loop;
  connect(dialog, &GlassDialog::openChanged, &loop, [&loop](bool open) {
    if (!open) QTimer::singleShot(170, &loop, &QEventLoop::quit);
  });
  connect(dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
  dialog->setOpen(true);
  loop.exec();
  dialog->deleteLater();
  if (!accepted) {
    qApp->quit();
    return;
  }
  settings_.termsAcceptedVersion = kTermsVersion;
  saveSettings();
}

void MainWindow::closeAgentPreviewTabs()
{
  // Agent browser tabs are transient: close them (freeing their renderer
  // memory) as soon as the turn that opened them finishes or fails.
  if (agentPreviewTabs_.isEmpty() || !preview_) return;
  QVector<int> indices = agentPreviewTabs_.values();
  std::sort(indices.begin(), indices.end(), std::greater<int>());
  for (int index : indices) {
    if (index >= 0 && index < preview_->tabCount()) preview_->closeTabAt(index);
  }
  agentPreviewTabs_.clear();
  agentPreviewRefs_.clear();
}

void MainWindow::onTurnFinished(const QString &sessionId, const QString &requestId)
{
  closeAgentPreviewTabs();
  live_.remove(requestId);
  requestSession_.remove(requestId);
  if (context_) {
    const Session *finished = store_->find(sessionId);
    const QString sessionWorkspace =
        finished && !finished->workspace.isEmpty() ? finished->workspace : workspace_.root();
    QStringList changed;
    if (finished) {
      for (const Change &change : finished->changes) {
        const QString path = QDir::isAbsolutePath(change.path)
            ? change.path
            : QDir(sessionWorkspace).filePath(change.path);
        if (!path.isEmpty()) changed.append(QDir::cleanPath(path));
      }
    }
    if (workspace_.root().isEmpty() || workspace_.root() == sessionWorkspace)
      static_cast<ContextPanel *>(context_)->refreshFileTabs(changed);
  }
  if (const Session *session = store_->find(sessionId)) {
    const int known = notifiedChangeCounts_.value(sessionId, 0);
    if (session->changes.size() > known) {
      QStringList turnPaths;
      for (int i = known; i < session->changes.size(); ++i) turnPaths.append(session->changes[i].path);
      notify(QStringLiteral("Files changed"), turnPaths.join(QStringLiteral(", ")),
             QStringLiteral("success"));
    }
    notifiedChangeCounts_[sessionId] = session->changes.size();
    QStringList allPaths;
    for (const Change &change : session->changes) allPaths.append(change.path);
    sidebar_->setChangedFiles(allPaths);
  }
  approvalQueue_.remove(sessionId);
  questionQueue_.remove(sessionId);
  planQueue_.remove(sessionId);
  ChatView *finishedOwner = owningChatView(sessionId);
  const bool finishedIsSide = finishedOwner && finishedOwner->sideSessionId() == sessionId;
  if (sessionId != activeSessionId_ && sessionId != sideSessionId_
      && !(registry_ && registry_->sideViewFor(sessionId))) {
    if (Session *doneSession = store_->find(sessionId)) {
      doneSession->extra[QStringLiteral("unread")] = true;
      store_->saveSoon();
    }
  }
  if (sessionId == activeSessionId_) updateComposerStats();
  refreshSidebar();
  if (sessionId == activeSessionId_) refreshTask();
  if (sessionId == sideSessionId_) refreshBtwPane();
  if (finishedOwner && finishedOwner != activeChatView()) {
    if (finishedIsSide) {
      if (finishedOwner->sidePane() && finishedOwner->sidePane()->isVisible())
        finishedOwner->refreshBtwPane();
      else
        finishedOwner->setDirty(true);
    } else {
      if (finishedOwner->isVisible()) finishedOwner->refreshFromStore();
      else finishedOwner->setDirty(true);
      setSessionAttention(sessionId, true);
    }
    finishedOwner->updatePanelsForSelf();
  }
  if (ThreadView *worker = workerTranscriptViews_.value(sessionId)) {
    if (const Session *session = store_->find(sessionId)) worker->setSession(*session, nullptr);
  }
  updateComposerState();
  refreshBackgroundBar();
  if (sessionId != sideSessionId_ && (!isActiveWindow() || sessionId != activeSessionId_)) {
    const Session *done = store_->find(sessionId);
    const QString title = done && !done->title.isEmpty() ? done->title : QStringLiteral("LazyCode");
    notifyUser(title, QStringLiteral("Task completed"), QStringLiteral("success"),
               QStringLiteral("Open task"), QStringLiteral("task:") + sessionId);
  }
  if (Session *doneSession = store_->find(sessionId);
      doneSession && doneSession->extra.contains(QStringLiteral("usedSkills"))) {
    doneSession->extra.remove(QStringLiteral("usedSkills"));
    store_->saveSoon();
  }
  dropLiveForSession(sessionId, QStringLiteral("Stopped"));
  maybeOfferRoutineSkill(sessionId);
  flushQueue(sessionId);
}

void MainWindow::onTurnFailed(const QString &sessionId, const QString &requestId,
                              const QString &message, bool aborted)
{
  if (sessionId == resumedSessionId_) {
    resumedSessionId_.clear();
    if (Session *session = store_->find(sessionId);
        session && session->hasGoal && session->goal.phase == QStringLiteral("active")) {
      Goal goal = session->goal;
      goal.phase = QStringLiteral("paused");
      store_->updateGoal(sessionId, goal);
    }
  }
  live_.remove(requestId);
  requestSession_.remove(requestId);
  approvalQueue_.remove(sessionId);
  questionQueue_.remove(sessionId);
  planQueue_.remove(sessionId);
  if (Session *failedSession = store_->find(sessionId)) {
    const QJsonArray usedArray = failedSession->extra.value(QStringLiteral("usedSkills")).toArray();
    QStringList usedNames;
    for (const QJsonValue &value : usedArray) {
      const QString name = value.toString().trimmed();
      if (!name.isEmpty() && !usedNames.contains(name)) usedNames.append(name);
    }
    const QString failedRoot = !failedSession->workspace.isEmpty()
        ? failedSession->workspace : workspace_.root();
    if (failedSession->extra.contains(QStringLiteral("usedSkills"))) {
      failedSession->extra.remove(QStringLiteral("usedSkills"));
      store_->saveSoon();
    }
    if (!aborted && !usedNames.isEmpty()) {
      for (const QString &name : usedNames) recordSkillFailure(name, failedRoot);
      showSkillAttentionOffers(sessionId, failedRoot, usedNames);
    }
  }
  if (sessionId != activeSessionId_ && sessionId != sideSessionId_) {
    if (Session *failedSession = store_->find(sessionId)) {
      failedSession->extra[QStringLiteral("unread")] = true;
      store_->saveSoon();
    }
  }
  if (!aborted) noteUsageLimitFailure(sessionId, message);
  closeAgentPreviewTabs();
  if (sessionId == activeSessionId_) {
    thread_->failAssistant(requestId, aborted ? QStringLiteral("Stopped") : message);
    refreshTask();
  } else if (sessionId == sideSessionId_ && sideThread_) {
    sideThread_->failAssistant(requestId, aborted ? QStringLiteral("Stopped") : message);
    refreshBtwPane();
  } else if (ThreadView *worker = workerTranscriptViews_.value(sessionId)) {
    worker->failAssistant(requestId, aborted ? QStringLiteral("Stopped") : message);
  } else if (ChatView *owner = owningChatView(sessionId)) {
    const bool isSide = owner->sideSessionId() == sessionId;
    if (isSide) {
      if (owner->sidePane() && owner->sidePane()->isVisible()) owner->refreshBtwPane();
      else owner->setDirty(true);
    } else {
      if (owner->isVisible()) owner->refreshFromStore();
      else owner->setDirty(true);
      setSessionAttention(sessionId, true);
    }
    owner->updatePanelsForSelf();
  }
  if (!aborted) {
    notify(QStringLiteral("Model request failed"),
           message.isEmpty() ? QStringLiteral("Unknown error") : message, QStringLiteral("error"));
  }
  refreshSidebar();
  updateComposerState();
  refreshBackgroundBar();
  dropLiveForSession(sessionId, QStringLiteral("Stopped"));
  // Flush on failure too: a queued follow-up otherwise strands forever and
  // the next user message overtakes it (sent before the older queued one).
  flushQueue(sessionId);
}

// Finalizes and forgets every live stream still attached to a session. Turn
// end already removes its own request; this sweeps orphans that a dropped or
// replayed request left behind (their panel would keep a "Working for" timer).
void MainWindow::dropLiveForSession(const QString &sessionId, const QString &reason)
{
  ThreadView *view = nullptr;
  ChatView *owner = owningChatView(sessionId);
  if (owner) {
    const bool isSide = owner->sideSessionId() == sessionId;
    if (isSide) {
      if (owner->sidePane() && owner->sidePane()->isVisible()) view = owner->sideThread();
    } else if (owner->isVisible()) {
      view = owner->thread();
    }
    if (!view) owner->setDirty(true);
  } else {
    view = workerTranscriptViews_.value(sessionId);
  }
  for (auto it = live_.begin(); it != live_.end();) {
    if (it.value().sessionId != sessionId) { ++it; continue; }
    if (view && view->hasLiveAssistant(it.key())) view->failAssistant(it.key(), reason);
    requestSession_.remove(it.key());
    it = live_.erase(it);
  }
}

// ------------------------------------------------------------------- panels
void MainWindow::recordView(const QString &sessionId)
{
  if (viewHistoryIndex_ >= 0 && viewHistoryIndex_ < viewHistory_.size()
      && viewHistory_[viewHistoryIndex_] == sessionId) {
    return;
  }
  viewHistory_.remove(viewHistoryIndex_ + 1, viewHistory_.size() - viewHistoryIndex_ - 1);
  viewHistory_.append(sessionId);
  viewHistoryIndex_ = viewHistory_.size() - 1;
  if (viewHistory_.size() > 50) {
    viewHistory_.removeFirst();
    viewHistoryIndex_ -= 1;
  }
  titleBar_->setCanGoBack(viewHistoryIndex_ > 0);
  titleBar_->setCanGoForward(false);
}

void MainWindow::goBack()
{
  if (pascalActive_) {
    leavePascal();
    return;
  }
  if (ideActive_) {
    leaveIde();
    return;
  }
  if (viewHistoryIndex_ <= 0) return;
  viewHistoryIndex_ -= 1;
  navigatingHistory_ = true;
  const QString target = viewHistory_[viewHistoryIndex_];
  if (target.isEmpty()) newTask(); else openSession(target);
  navigatingHistory_ = false;
  titleBar_->setCanGoBack(viewHistoryIndex_ > 0);
  titleBar_->setCanGoForward(viewHistoryIndex_ + 1 < viewHistory_.size());
}

void MainWindow::goForward()
{
  if (viewHistoryIndex_ + 1 >= viewHistory_.size()) return;
  viewHistoryIndex_ += 1;
  navigatingHistory_ = true;
  const QString target = viewHistory_[viewHistoryIndex_];
  if (target.isEmpty()) newTask(); else openSession(target);
  navigatingHistory_ = false;
  titleBar_->setCanGoBack(viewHistoryIndex_ > 0);
  titleBar_->setCanGoForward(viewHistoryIndex_ + 1 < viewHistory_.size());
}

void MainWindow::attachAttachmentResolver(Composer *composer)
{
  if (!composer) return;
  composer->setAttachmentResolver([this](const QString &, const QString &contextId) {
    if (!store_) return QJsonObject();
    for (const Session &session : store_->sessions()) {
      for (const Message &message : session.messages) {
        for (const QJsonValue &value : message.attachments) {
          const QJsonObject record = value.toObject();
          if (record.value(QStringLiteral("contextId")).toString() == contextId) return record;
        }
      }
    }
    return QJsonObject();
  });
}

PreviewPanel *MainWindow::ensurePreviewPanel()
{
  if (preview_) return preview_;
  preview_ = new PreviewPanel(centralWidget());
  preview_->hide();
  if (settings_.previewPanelWidth > 0) preview_->setFixedWidth(settings_.previewPanelWidth);
  if (!workspace_.root().isEmpty()) preview_->setWorkspace(workspace_.root());
  connect(preview_, &PreviewPanel::closeRequested, this, [this] {
    preview_->hide();
    applyPanelWidths();
  });
  connect(preview_, &PreviewPanel::toastRequested, this, [this](const QString &message, bool error) {
    toast(message, error);
  });
  // Keep agent tab indices valid when the user closes a tab row manually
  // (previously only tool-driven closes fixed indices up, so a manual
  // close before an agent tab left agentPreviewTabs_ pointing at the
  // wrong tab). Snapshot refs are keyed by tab position, so drop them.
  connect(preview_, &PreviewPanel::tabClosed, this, [this](int closed) {
    for (auto it = agentPreviewTabs_.begin(); it != agentPreviewTabs_.end(); ++it) {
      if (*it > closed) *it -= 1;
    }
    agentPreviewRefs_.clear();
  });
  if (previewPlaceholder_ && bodyLayout_) {
    const int index = bodyLayout_->indexOf(previewPlaceholder_);
    bodyLayout_->removeWidget(previewPlaceholder_);
    delete previewPlaceholder_;
    previewPlaceholder_ = nullptr;
    bodyLayout_->insertWidget(qMax(0, index), preview_);
  } else if (bodyLayout_) {
    bodyLayout_->addWidget(preview_);
  }
  return preview_;
}

void MainWindow::togglePreview()
{
  ensurePreviewPanel();
  if (preview_->isVisible()) {
    preview_->hide();
    applyPanelWidths();
    return;
  }
  preview_->setWorkspace(workspace_.root());
  // Create-or-reuse the web view and start loading before the panel paints,
  // so the first open doesn't show an empty panel while Chromium spawns.
  preview_->openDefaultFile();
  preview_->show();
  preview_->raise();
  applyPanelWidths();
}

// .context 48% (46% while the preview is open) min 400 max 860;
// .preview 44% min 340 max 780 (48%/300px at <=1180px window widths).
int MainWindow::maxSidePanelWidth(bool includePreview) const
{
  if (!centralWidget()) return 860;
  const int width = centralWidget()->width();
  const int dockWidth = 0;
  const int sidebarWidth = sidebar_ && sidebar_->isVisible() ? sidebar_->width() : 0;
  const int swarmWidth = swarmPanel_ && swarmPanel_->isVisible() ? swarmPanel_->width() : 0;
  const int previewWidth = includePreview && preview_ && preview_->isVisible() ? preview_->width() : 0;
  const int handles = (contextHandle_ && contextHandle_->isVisible() ? contextHandle_->width() : 0)
      + (previewHandle_ && previewHandle_->isVisible() ? previewHandle_->width() : 0);
  const int available = width - dockWidth - sidebarWidth - swarmWidth - previewWidth - handles;
  return qMax(300, available - 380);
}

void MainWindow::applyPanelWidths()
{
  if (!centralWidget()) return;
  const int width = centralWidget()->width();
  if (width <= 0) return;
  const bool previewOpen = preview_ && preview_->isVisible();
  const int dockWidth = 0;
  const int sidebarWidth = sidebar_ && sidebar_->isVisible() ? sidebar_->width() : 0;
  const int swarmWidth = swarmPanel_ && swarmPanel_->isVisible() ? swarmPanel_->width() : 0;
  const int handles = (contextHandle_ && contextHandle_->isVisible() ? contextHandle_->width() : 0)
      + (previewHandle_ && previewHandle_->isVisible() ? previewHandle_->width() : 0);
  const int available = qMax(0, width - dockWidth - sidebarWidth - swarmWidth - handles);
  const int maxSide = qMax(300, available - 380);
  if (context_ && context_->isOpen()) {
    const int pct = previewOpen ? 46 : 48;
    const int wanted = settings_.contextPanelWidth > 0 ? settings_.contextPanelWidth
                                                       : available * pct / 100;
    const int finalMax = previewOpen ? qMax(300, maxSide - (preview_->width() > 0 ? preview_->width() : 0)) : maxSide;
    context_->setMaximumWidth(qMax(300, finalMax));
    context_->setFixedWidth(qBound(300, qMin(wanted, finalMax), qMax(300, finalMax)));
  }
  if (contextHandle_) contextHandle_->setVisible(context_ && context_->isOpen());
  if (previewOpen) {
    const int autoWidth = available <= 1180 ? qBound(260, available * 48 / 100, 780)
                                            : qBound(300, available * 44 / 100, 780);
    const int wanted = settings_.previewPanelWidth > 0 ? settings_.previewPanelWidth : autoWidth;
    const int ctxW = context_ && context_->isOpen() ? context_->width() : 0;
    const int finalMax = qMax(260, maxSide - ctxW);
    preview_->setMaximumWidth(qMax(260, finalMax));
    preview_->setFixedWidth(qBound(260, qMin(wanted, finalMax), qMax(260, finalMax)));
  }
  if (previewHandle_) previewHandle_->setVisible(previewOpen);
}

// DeepSeek Harness conversation widths: the transcript column is adaptive
// (or the dragged preference) and the composer card stays 32px wider than
// it, so the input, goal bar, usage bar and queue line up with the messages.
void MainWindow::applyConversationWidths()
{
  if (ChatView *view = activeChatView()) view->applyConversationWidths();
}

void MainWindow::toggleTerminal()
{
  if (!terminal_) return;
  auto *panel = static_cast<TerminalPanel *>(terminal_);
  if (terminal_->isVisible()) {
    // terminal-panel.js toggle(false): closing ends the shell.
    panel->closeSession();
    terminal_->hide();
    refreshBackgroundBar();
    return;
  }
  if (centralWidget()) {
    const QRect area = centralWidget()->rect();
    terminal_->setGeometry(48, qMax(0, area.height() - 24 - 276), qMax(200, area.width() - 48 - 24), 276);
  }
  terminal_->show();
  terminal_->raise();
  fadeIn(terminal_, 200); // terminal-in
  panel->ensureStarted();
  refreshBackgroundBar();
}

void MainWindow::toggleContextPanel()
{
  if (!context_) return;
  if (context_->isOpen()) context_->closePanel();
  else showEnvironmentPanel();
  if (home_) home_->setCompact(context_->isOpen());
}

void MainWindow::toggleSwarmPanel()
{
  if (!swarmPanel_) return;
  if (swarmPanel_->isVisible()) {
    swarmPanel_->hide();
    applyPanelWidths();
    return;
  }
  showSwarmPanel();
}

void MainWindow::showSwarmPanel()
{
  if (!swarmPanel_) return;
  activeSwarmId_ = activeSessionId_.isEmpty()
      ? QString()
      : SwarmManager::swarmIdFor(store_, activeSessionId_);
  swarmPanel_->setSwarmId(activeSwarmId_);
  swarmPanel_->show();
  swarmPanel_->raise();
  swarmPanel_->refresh();
  applyPanelWidths();
}

void MainWindow::showEnvironmentPanel()
{
  if (!context_) return;
  EnvironmentData data;
  data.workspace = activeSession() && !activeSession()->workspace.isEmpty()
      ? activeSession()->workspace : workspace_.root();
  if (const Session *session = activeSession()) data.changes = session->changes;
  data.recentFiles = recentFiles_;
  context_->showEnvironment(data);
}

DockerPanel *MainWindow::ensureDockerPanel()
{
  if (dockerPanel_) return dockerPanel_;
  dockerPanel_ = new DockerPanel(centralWidget());
  dockerPanel_->setFixedHeight(settings_.dockerPanelHeight);
  dockerPanel_->hide();
  connect(dockerPanel_, &DockerPanel::closeRequested, this, [this] { dockerPanel_->hide(); });
  connect(dockerPanel_, &DockerPanel::heightChanged, this, [this](int height) {
    settings_.dockerPanelHeight = height;
    saveSettings();
  });
  connect(dockerPanel_, &DockerPanel::toastRequested, this, [this](const QString &message, bool error) {
    toast(message, error);
  });
  if (dockerPlaceholder_ && outerLayout_) {
    const int index = outerLayout_->indexOf(dockerPlaceholder_);
    outerLayout_->removeWidget(dockerPlaceholder_);
    delete dockerPlaceholder_;
    dockerPlaceholder_ = nullptr;
    outerLayout_->insertWidget(qMax(0, index), dockerPanel_);
  } else if (outerLayout_) {
    outerLayout_->addWidget(dockerPanel_);
  }
  return dockerPanel_;
}

void MainWindow::showDockerPanel()
{
  ensureDockerPanel();
  if (dockerPanel_->isVisible()) {
    dockerPanel_->hide();
    return;
  }
  const QString root = activeSession() && !activeSession()->workspace.isEmpty()
      ? activeSession()->workspace : workspace_.root();
  dockerPanel_->setWorkspace(root);
  dockerPanel_->show();
  dockerPanel_->raise();
}

// app.js editGoal: prompt for the objective, set or update.
void MainWindow::editGoalPrompt()
{
  Session *session = store_->find(activeSessionId_);
  if (!session) return;
  const bool hasGoal = session->hasGoal;
  bool accepted = false;
  const QString objective = glassGetText(
      this, hasGoal ? QStringLiteral("Edit goal") : QStringLiteral("Set a goal"),
      QStringLiteral("What should the agent achieve?"),
      hasGoal ? session->goal.objective : QString(), &accepted).trimmed();
  if (!accepted) return;
  if (objective.isEmpty()) return;
  if (hasGoal) {
    Goal goal = session->goal;
    goal.objective = objective.left(4000);
    store_->updateGoal(session->id, goal);
    if (goal.phase == QStringLiteral("active")) agent_->setGoalArmed(session->id, true);
  } else {
    store_->setGoal(session->id, objective, settings_.maxGoalRounds);
    agent_->setGoalArmed(session->id, true);
  }
  updateGoalBar();
  refreshSidebar();
}

// conversations.js clear() semantics shared by /clear and the task menu.
void MainWindow::clearActiveSession()
{
  clearSession(activeSessionId_);
}

void MainWindow::clearSession(const QString &sessionId)
{
  Session *session = store_->find(sessionId);
  if (!session) return;
  ChatView *owner = owningChatView(sessionId);
  agent_->cancelGoalWakeup(sessionId);
  agent_->clearApprovals(sessionId);
  agent_->revokeBridgeSession(sessionId); // stops background processes, drops per-session loop state
  const QString ownerSideId = owner ? owner->sideSessionId() : sideSessionId_;
  if (!ownerSideId.isEmpty()) {
    const Session *side = store_->find(ownerSideId);
    if (!side || side->extra.value(QStringLiteral("btwParent")).toString() == sessionId) {
      if (owner) closeBtwPaneFor(owner);
      else closeBtwPane();
    }
  }
  queues_.remove(sessionId);
  approvalQueue_.remove(sessionId);
  questionQueue_.remove(sessionId);
  planQueue_.remove(sessionId);
  notifiedChangeCounts_.remove(sessionId);
  session->messages.clear();
  session->changes.clear();
  session->attachments = QJsonArray();
  for (const QString &field : {QStringLiteral("claudeSessionId"), QStringLiteral("opencodeSessionId"),
                               QStringLiteral("antigravitySessionId"), QStringLiteral("opencodeAcpSessionId"),
                               QStringLiteral("antigravityAcpSessionId"), QStringLiteral("engineWorkspace"),
                               QStringLiteral("todos"), QStringLiteral("compactedArchive"),
                               QStringLiteral("compactionArchiveStack"), QStringLiteral("goalWakeup")}) {
    session->extra.remove(field);
  }
  session->hasGoal = false;
  session->goal = Goal();
  session->title = QStringLiteral("New task");
  store_->save();
  if (owner) {
    owner->updateHeaderForSelf();
    setSessionTitle(sessionId, session->title);
    if (owner->isVisible()) owner->refreshFromStore();
    else owner->setDirty(true);
    owner->updatePanelsForSelf();
  }
  refreshTask();
  refreshSidebar();
  toast(QStringLiteral("Task cleared"));
}

void MainWindow::refreshSlashSkills()
{
  const auto pairsFor = [this](const QString &root) {
    QVector<QPair<QString, QString>> pairs;
    for (const Skill &skill : discoverSkills(root, settings_.disabledSkills))
      pairs.append({skill.name, skill.description});
    return pairs;
  };
  if (home_ && home_->composer())
    home_->composer()->setSlashSkills(pairsFor(workspace_.root()));
  if (registry_) {
    for (ChatView *view : registry_->views()) {
      const Session *session = store_ ? store_->find(view->sessionId()) : nullptr;
      const QString root = session && !session->workspace.isEmpty()
          ? session->workspace
          : workspace_.root();
      const auto pairs = pairsFor(root);
      if (view->composer()) view->composer()->setSlashSkills(pairs);
      if (view->sideComposer()) view->sideComposer()->setSlashSkills(pairs);
    }
    return;
  }
  const QString root = activeSession() && !activeSession()->workspace.isEmpty()
                           ? activeSession()->workspace
                           : workspace_.root();
  const auto pairs = pairsFor(root);
  if (taskComposer_) taskComposer_->setSlashSkills(pairs);
  if (sideComposer_) sideComposer_->setSlashSkills(pairs);
}

void MainWindow::handleSkillRequest(Composer *composer, const QString &name, const QString &argument)
{
  ChatView *owner = nullptr;
  bool isSideComposer = false;
  if (registry_) {
    for (ChatView *view : registry_->views()) {
      if (view->composer() == composer) { owner = view; isSideComposer = false; break; }
      if (view->sideComposer() == composer) { owner = view; isSideComposer = true; break; }
    }
  }
  const Session *ownerSession = owner && store_ ? store_->find(owner->sessionId())
                                                : activeSession();
  const QString root = ownerSession && !ownerSession->workspace.isEmpty()
                           ? ownerSession->workspace
                           : workspace_.root();
  const QVector<Skill> skills = discoverSkills(root, settings_.disabledSkills);
  const Skill *found = nullptr;
  for (const Skill &skill : skills) {
    if (skill.name.compare(name, Qt::CaseInsensitive) == 0) {
      found = &skill;
      break;
    }
  }
  if (!found) {
    toast(QStringLiteral("Unknown skill: %1").arg(name), true);
    refreshSlashSkills();
    return;
  }
  const QString body = loadSkillBody(*found);
  if (body.trimmed().isEmpty()) {
    toast(QStringLiteral("Skill %1 has no readable body").arg(found->name), true);
    return;
  }
  QString targetSessionId;
  if (owner) {
    if (composer == owner->sideComposer() && !owner->sideSessionId().isEmpty())
      targetSessionId = owner->sideSessionId();
    else
      targetSessionId = owner->sessionId();
  } else {
    targetSessionId = activeSessionId_;
  }
  noteSkillUse(found->name, targetSessionId, root);
  if (!argument.trimmed().isEmpty()) {
    const QString content = QStringLiteral("[Skill loaded: %1]\nFolder: %2\nFiles: %3\n\n%4\n\n---\n\n%5")
                                .arg(found->name, found->folderPath,
                                     found->files.join(QStringLiteral(", ")), body,
                                     argument.trimmed());
    if (isSideComposer || (owner && owner->sideSessionId() == ownerSession->id
                           && composer == owner->sideComposer())) {
      if (owner) applyFocusedChatView(owner);
      submitBtw(content, QJsonArray());
      return;
    }
    const QString targetId = owner ? owner->sessionId() : activeSessionId_;
    Session *session = targetId.isEmpty() ? nullptr : store_->find(targetId);
    if (!session) {
      toast(QStringLiteral("Open a task first"), true);
      return;
    }
    if (owner) applyFocusedChatView(owner);
    startTurn(session->id, content, session->mode, QJsonArray());
    return;
  }
  if (composer) composer->setPendingSkill(found->name, body);
  toast(QStringLiteral("Skill loaded: %1 — type your message").arg(found->name));
}

namespace {
QString skillScopeOf(const Skill &skill)
{
  return skill.source == QStringLiteral("project") ? QStringLiteral("project")
                                                   : QStringLiteral("global");
}
} // namespace

void MainWindow::noteSkillUse(const QString &skillName, const QString &sessionId,
                              const QString &workspaceRoot)
{
  if (skillName.trimmed().isEmpty()) return;
  recordSkillUse(skillName, workspaceRoot);
  Session *session = store_ && !sessionId.isEmpty() ? store_->find(sessionId) : nullptr;
  if (!session) return;
  QJsonArray used = session->extra.value(QStringLiteral("usedSkills")).toArray();
  bool present = false;
  for (const QJsonValue &value : used) {
    if (value.toString().compare(skillName, Qt::CaseInsensitive) == 0) {
      present = true;
      break;
    }
  }
  if (!present) {
    used.append(skillName);
    session->extra[QStringLiteral("usedSkills")] = used;
    store_->saveSoon();
  }
}

void MainWindow::makeSkillFromChat()
{
  const Session *session = activeSession();
  if (!session) {
    toast(QStringLiteral("Open a chat with a completed workflow first."), true);
    return;
  }
  const QString root = !session->workspace.isEmpty() ? session->workspace : workspace_.root();
  const Workflow workflow = workflowFromSession(*session, root);
  if (workflow.steps.size() < 2) {
    toast(QStringLiteral("Nothing to save yet — this chat has no completed multi-step workflow."),
          true);
    return;
  }
  beginSkillDraft(workflow, RoutineCandidate(), root,
                  QStringLiteral("Save as skill from this chat"));
}

void MainWindow::beginSkillDraft(const Workflow &workflow, const RoutineCandidate &routine,
                                 const QString &workspaceRoot, const QString &heading)
{
  if (workflow.steps.size() < 2) {
    toast(QStringLiteral("Nothing to save yet — this chat has no completed multi-step workflow."),
          true);
    return;
  }
  if (!skillDraftClient_) skillDraftClient_ = new SkillDraftClient(this);
  const ModelConfig cfg = modelConfig();
  SkillModelEndpoint endpoint;
  endpoint.baseUrl = cfg.baseUrl;
  endpoint.apiKey = cfg.apiKey;
  endpoint.model = cfg.model;
  endpoint.providerHint = cfg.providerHint;
  auto routineCopy = std::make_shared<RoutineCandidate>(routine);
  const QString root = workspaceRoot;
  const QString headingCopy = heading;
  skillDraftClient_->request(
      endpoint, workflow, root, QString(), 
      [this, root, headingCopy, routineCopy](const SkillDraft &draftIn) {
        SkillDraft draft = draftIn;
        if (!routineCopy->signature.isEmpty()) {
          draft.sourceSignature = routineCopy->signature;
          draft.sessionIds = routineCopy->sessionIds;
        }
        QString originalBody;
        const QVector<Skill> skills = discoverSkills(root, settings_.disabledSkills, true);
        for (const Skill &skill : skills) {
          if (skill.name.compare(draft.name, Qt::CaseInsensitive) == 0) {
            originalBody = loadSkillBody(skill);
            break;
          }
        }
        SkillDraftDialog dialog(this);
        dialog.setDraft(draft, originalBody, root, settings_.disabledSkills, headingCopy,
                        routineCopy->signature.isEmpty()
                            ? QStringLiteral("Drafted from this chat")
                            : QStringLiteral("Drafted from a repeated routine"));
        connect(&dialog, &SkillDraftDialog::installed, this, [this](const QString &name) {
          refreshSlashSkills();
          toast(QStringLiteral("Skill saved: %1").arg(name));
        });
        dialog.exec();
        refreshSlashSkills();
      });
}

void MainWindow::openSkillEditor(const QString &skillName, const QString &workspaceRoot)
{
  const QVector<Skill> skills = discoverSkills(workspaceRoot, settings_.disabledSkills, true);
  const Skill *found = nullptr;
  for (const Skill &skill : skills) {
    if (skill.name.compare(skillName, Qt::CaseInsensitive) == 0) {
      found = &skill;
      break;
    }
  }
  if (!found) {
    toast(QStringLiteral("Skill not found: %1").arg(skillName), true);
    return;
  }
  const QString body = loadSkillBody(*found);
  SkillDraft draft;
  draft.name = found->name;
  draft.title = found->name;
  draft.description = found->description;
  draft.body = body;
  SkillDraftDialog dialog(this);
  dialog.setDraft(draft, body, workspaceRoot, settings_.disabledSkills,
                  QStringLiteral("Update skill: %1").arg(found->name),
                  QStringLiteral("Edited"));
  connect(&dialog, &SkillDraftDialog::installed, this, [this](const QString &name) {
    refreshSlashSkills();
    toast(QStringLiteral("Skill updated: %1").arg(name));
  });
  dialog.exec();
  refreshSlashSkills();
}

void MainWindow::maybeOfferRoutineSkill(const QString &sessionId)
{
  if (!store_) return;
  const Session *finished = store_->find(sessionId);
  QString root = finished && !finished->workspace.isEmpty() ? finished->workspace
                                                            : workspace_.root();
  if (root.trimmed().isEmpty()) return;
  const QString cleanRoot = QDir::cleanPath(root);
  QVector<Session> sessions;
  for (const Session &session : store_->sessions()) {
    if (!session.extra.value(QStringLiteral("btwParent")).toString().isEmpty()
        || !session.extra.value(QStringLiteral("subagentParent")).toString().isEmpty())
      continue;
    const QString sessionRoot = session.workspace.isEmpty() ? root : session.workspace;
    if (QDir::cleanPath(sessionRoot).compare(cleanRoot, Qt::CaseSensitive) != 0) continue;
    sessions.append(session);
  }
  if (sessions.size() < 3) return;
  const QVector<RoutineCandidate> candidates = detectRoutines(sessions, root, 3, 0.7);
  for (const RoutineCandidate &candidate : candidates) {
    if (routineHandled(candidate.signature)) continue;
    ChatView *view = candidate.sessionIds.isEmpty()
        ? nullptr : owningChatView(candidate.sessionIds.last());
    if (!view) view = owningChatView(sessionId);
    if (!view) view = activeChatView();
    if (!view || skillOffers_.contains(view)) continue;
    SkillOfferState state;
    state.kind = QStringLiteral("routine");
    state.signature = candidate.signature;
    state.workspaceRoot = root;
    state.routine = candidate;
    if (!candidate.workflows.isEmpty()) state.workflow = candidate.workflows.first();
    skillOffers_.insert(view, state);
    view->showSkillOffer(
        QStringLiteral("Repeated workflow seen in %1 sessions: %2 — save it as a reusable skill?")
            .arg(candidate.sessionIds.size())
            .arg(candidate.title),
        QStringLiteral("Save as skill"), false);
    break;
  }
}

void MainWindow::showSkillAttentionOffers(const QString &sessionId, const QString &workspaceRoot,
                                          const QStringList &skillNames)
{
  for (const QString &name : skillNames) {
    const SkillUsage usage = skillUsage(name, workspaceRoot);
    if (!skillNeedsAttention(usage)) continue;
    const QString key = name.toLower() + QLatin1Char('|') + QDir::cleanPath(workspaceRoot);
    if (attentionOffered_.contains(key)) continue;
    ChatView *view = owningChatView(sessionId);
    if (!view) view = activeChatView();
    if (!view) continue;
    attentionOffered_.insert(key);
    SkillOfferState state;
    state.kind = QStringLiteral("attention");
    state.skillName = name;
    state.workspaceRoot = workspaceRoot;
    skillOffers_.insert(view, state);
    view->showSkillOffer(skillAttentionOffer(usage), QStringLiteral("Update skill"), true);
    break;
  }
}

void MainWindow::handleSkillOfferPrimary(ChatView *view)
{
  const auto it = skillOffers_.find(view);
  if (it == skillOffers_.end()) return;
  SkillOfferState state = it.value();
  skillOffers_.erase(it);
  if (view) view->hideSkillOffer();
  if (state.kind == QStringLiteral("routine")) {
    markRoutineHandled(state.signature);
    Workflow workflow = state.workflow;
    for (const Workflow &candidate : state.routine.workflows) {
      if (candidate.steps.size() > workflow.steps.size()) workflow = candidate;
    }
    beginSkillDraft(workflow, state.routine, state.workspaceRoot,
                    QStringLiteral("Save as skill"));
  } else if (state.kind == QStringLiteral("attention")) {
    openSkillEditor(state.skillName, state.workspaceRoot);
  }
}

void MainWindow::handleSkillOfferRetire(ChatView *view)
{
  const auto it = skillOffers_.find(view);
  if (it == skillOffers_.end()) return;
  SkillOfferState state = it.value();
  if (state.kind != QStringLiteral("attention")) return;
  skillOffers_.erase(it);
  if (view) view->hideSkillOffer();
  QString scope = QStringLiteral("global");
  const QVector<Skill> skills = discoverSkills(state.workspaceRoot, settings_.disabledSkills, true);
  for (const Skill &skill : skills) {
    if (skill.name.compare(state.skillName, Qt::CaseInsensitive) == 0) {
      scope = skillScopeOf(skill);
      break;
    }
  }
  QString error;
  if (!retireSkill(state.skillName, scope, state.workspaceRoot, true, settings_.disabledSkills,
                   &error)) {
    toast(error, true);
    return;
  }
  refreshSlashSkills();
  toast(QStringLiteral("Retired skill: %1").arg(state.skillName));
}

void MainWindow::handleSkillOfferDismiss(ChatView *view)
{
  const auto it = skillOffers_.find(view);
  if (it != skillOffers_.end()) {
    if (it->kind == QStringLiteral("routine")) markRoutineHandled(it->signature);
    skillOffers_.erase(it);
  }
  if (view) view->hideSkillOffer();
}

void MainWindow::handleCommand(const QString &command, const QString &argument)
{
  if (command == QStringLiteral("/help")) {
    toast(QStringLiteral("Commands: /model · /agent · /ask · /btw · /compact · /uncompact · /clear · /new · /goal · "
                         "/pin · /rename · /files · /terminal · /settings · /theme · /usage · "
                         "/make-skill · /help"));
    return;
  }
  if (command == QStringLiteral("/make-skill") || command == QStringLiteral("/make_skill")) {
    makeSkillFromChat();
    return;
  }
  if (command == QStringLiteral("/new")) {
    newTask();
    return;
  }
  if (command == QStringLiteral("/settings")) {
    showSettings();
    return;
  }
  if (command == QStringLiteral("/usage")) {
    showUsage();
    return;
  }
  if (command == QStringLiteral("/terminal")) {
    if (ideActive_ && idePage_) idePage_->showTerminal();
    else toggleTerminal();
    return;
  }
  if (command == QStringLiteral("/studio") || command == QStringLiteral("/pascal")) {
    showPascal();
    return;
  }
  if (command == QStringLiteral("/files")) {
    if (ideActive_ && idePage_) {
      idePage_->showActivityPage(0);
    } else if (sidebar_) {
      sidebar_->setCollapsed(false);
      sidebar_->setView(QStringLiteral("files"));
      sidebar_->refreshFiles();
    }
    return;
  }
  if (command == QStringLiteral("/theme")) {
    settings_.theme = ThemeManager::instance().isDark() ? QStringLiteral("charcoal-light")
                                                        : QStringLiteral("charcoal-dark");
    saveSettings();
    applySettings();
    return;
  }
  if (command == QStringLiteral("/model")) {
    showSettingsTab(QStringLiteral("models"));
    return;
  }
  if (command == QStringLiteral("/btw")) {
    // Side question (T3 split chat): opens the split pane beside this task
    // (optionally answering the given question immediately) without
    // interrupting or entering the parent task's conversation. From the
    // home screen there is no task yet, so create one first (empty main
    // pane) and open the side pane beside it.
    if (activeSessionId_.isEmpty() || !store_->find(activeSessionId_)) {
      if (!ensureModelReady()) return;
      if (workspace_.root().isEmpty() || !QFileInfo(workspace_.root()).isDir()) {
        openProject();
        if (workspace_.root().isEmpty() || !QFileInfo(workspace_.root()).isDir()) {
          toast(QStringLiteral("Open a project folder first"), false);
          return;
        }
      }
      const QString id =
          store_->create(QStringLiteral("New task"), workspace_.root(), QStringLiteral("agent"),
                         sessionModelFor(settings_))
              .id;
      openSession(id);
    }
    openBtwPane(activeSessionId_, argument);
    return;
  }
  if (activeSessionId_.isEmpty()) {
    toast(QStringLiteral("Open a task first"), true);
    return;
  }
  Session *session = store_->find(activeSessionId_);
  if (!session) return;
  if (command == QStringLiteral("/agent") || command == QStringLiteral("/ask")
      || command == QStringLiteral("/plan") || command == QStringLiteral("/debug")) {
    session->mode = command.mid(1);
    store_->save();
    refreshTask();
    return;
  }
  if (command == QStringLiteral("/pin")) {
    session->pinned = !session->pinned;
    store_->save();
    refreshTask();
    refreshSidebar();
    toast(session->pinned ? QStringLiteral("Task pinned") : QStringLiteral("Task unpinned"));
    return;
  }
  if (command == QStringLiteral("/rename")) {
    bool ok = false;
    const QString title = glassGetText(this, QStringLiteral("Rename task"),
                                       QStringLiteral("Task name"), session->title, &ok);
    if (!ok || title.trimmed().isEmpty()) return;
    session->title = title.trimmed().left(60);
    store_->save();
    if (ChatView *view = owningChatView(session->id)) view->updateHeaderForSelf();
    setSessionTitle(session->id, session->title);
    refreshTask();
    refreshSidebar();
    return;
  }

  if (command == QStringLiteral("/compact")) {
    if (!argument.trimmed().isEmpty()) {
      toast(QStringLiteral("Usage: /compact (no arguments)"), true);
      return;
    }
    if (agent_->isRunning(session->id)) {
      toast(QStringLiteral("Stop the running response before compacting this task."), true);
      return;
    }
    agent_->compactSession(session->id, modelConfig(), false);
    return;
  }
  if (command == QStringLiteral("/uncompact")) {
    if (!argument.trimmed().isEmpty()) {
      toast(QStringLiteral("Usage: /uncompact (no arguments)"), true);
      return;
    }
    if (agent_->isRunning(session->id)) {
      toast(QStringLiteral("Stop the running response before restoring this task."), true);
      return;
    }
    const int restored = agent_->restoreLastCompaction(session->id);
    toast(restored > 0 ? QStringLiteral("Compaction undone - %1 earlier messages restored").arg(restored)
                       : QStringLiteral("Nothing to restore: no compaction archive for this task"),
          restored == 0);
    return;
  }
  if (command == QStringLiteral("/review")) {
    // Kilo /review (scoped v1): read-only review turn over a git diff scope,
    // run in ask mode with a fixed high-confidence-findings template.
    if (agent_->isRunning(session->id)) {
      toast(QStringLiteral("Stop the running response before starting a review."), true);
      return;
    }
    const QString root = session->workspace.isEmpty() ? workspace_.root() : session->workspace;
    const QString scopeWord = argument.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts)
                                  .value(0)
                                  .toLower();
    QString statCommand;
    QString diffCommand;
    QString scopeLabel;
    if (scopeWord == QStringLiteral("staged")) {
      scopeLabel = QStringLiteral("staged changes");
      statCommand = QStringLiteral("git diff --cached --stat");
      diffCommand = QStringLiteral("git diff --cached");
    } else if (scopeWord == QStringLiteral("branch")) {
      scopeLabel = QStringLiteral("branch changes");
      const QString base = QStringLiteral(
          "$(git merge-base HEAD @{upstream} 2>/dev/null || git merge-base HEAD origin/main 2>/dev/null "
          "|| git merge-base HEAD origin/master 2>/dev/null || echo HEAD)");
      statCommand = QStringLiteral("git diff ") + base + QStringLiteral(" --stat");
      diffCommand = QStringLiteral("git diff ") + base;
    } else if (scopeWord.isEmpty() || scopeWord == QStringLiteral("uncommitted")) {
      scopeLabel = QStringLiteral("uncommitted changes");
      statCommand = QStringLiteral("git diff HEAD --stat");
      diffCommand = QStringLiteral("git diff HEAD");
    } else {
      toast(QStringLiteral("Usage: /review [uncommitted|staged|branch]"), true);
      return;
    }
    const auto gitOut = [&root](const QString &script) {
      QProcess process;
      process.setProgram(QStringLiteral("/bin/sh"));
      process.setArguments({QStringLiteral("-c"), script});
      process.setWorkingDirectory(root);
      process.setStandardErrorFile(QProcess::nullDevice());
      process.start();
      if (!process.waitForStarted(5000)) return QString();
      if (!process.waitForFinished(20000)) {
        process.kill();
        process.waitForFinished(500);
        return QString();
      }
      return QString::fromUtf8(process.readAllStandardOutput());
    };
    const QString stat = gitOut(statCommand).trimmed();
    QString diff = gitOut(diffCommand);
    const QString untracked = scopeLabel == QStringLiteral("uncommitted changes")
                                  ? gitOut(QStringLiteral("git ls-files --others --exclude-standard")).trimmed()
                                  : QString();
    if (stat.isEmpty() && diff.trimmed().isEmpty() && untracked.isEmpty()) {
      toast(QStringLiteral("Nothing to review: no %1 in this project (or not a git repository).").arg(scopeLabel), true);
      return;
    }
    QString diffBody = diff.left(12000);
    if (diff.size() > 12000) {
      diffBody += QStringLiteral("\n…[diff truncated at 12000 chars; read the changed files directly for the rest]…");
    }
    const QString prompt =
        QStringLiteral("Review the %1 below. This is a READ-ONLY review: do not edit files.\n"
                       "Report only high-confidence findings, each as: path:line — why it matters — "
                       "the finding — a concrete suggested fix. Check correctness bugs, security issues, "
                       "error handling, performance risks, missing tests, and unclear code. Prefer no "
                       "findings over speculative ones; if the change looks good, say so briefly.\n\n"
                       "Changed files:\n%2\n\nDiff:\n%3")
            .arg(scopeLabel, stat.isEmpty() ? QStringLiteral("(see diff)") : stat, diffBody)
            + (untracked.isEmpty()
                   ? QString()
                   : QStringLiteral("\n\nUntracked files (new, not in diff):\n") + untracked);
    startTurn(session->id, prompt, QStringLiteral("ask"), QJsonArray());
    return;
  }
  if (command == QStringLiteral("/clear")) {
    clearActiveSession();
    return;
  }
  if (command == QStringLiteral("/goal")) {
    // DSH command-goal grammar: /goal [<objective>|clear|edit <objective>|pause|resume]
    const QString arg = argument.trimmed();
    const QString control = arg.toLower();
    if (arg.isEmpty()) {
      if (goalBar_) goalBar_->setVisible(true);
      updateGoalBar();
      return;
    }
    if (control == QStringLiteral("clear")) {
      agent_->setGoalArmed(session->id, false);
      store_->clearGoal(session->id);
      updateGoalBar();
      refreshSidebar();
      toast(QStringLiteral("Goal cleared"));
      return;
    }
    if (control == QStringLiteral("pause") || control == QStringLiteral("resume")) {
      if (!session->hasGoal) {
        toast(QStringLiteral("No goal is currently set; /goal %1 requires one.").arg(control), true);
        return;
      }
      Goal goal = session->goal;
      goal.phase = control == QStringLiteral("pause") ? QStringLiteral("paused") : QStringLiteral("active");
      if (goal.phase == QStringLiteral("paused")) goal.blockedCode.clear();
      store_->updateGoal(session->id, goal);
      agent_->setGoalArmed(session->id, goal.phase == QStringLiteral("active"));
      updateGoalBar();
      toast(control == QStringLiteral("pause") ? QStringLiteral("Goal paused") : QStringLiteral("Goal resumed"));
      return;
    }
    if (control == QStringLiteral("edit")) {
      toast(QStringLiteral("Goal editing requires a replacement objective. Usage: /goal edit <objective>"), true);
      return;
    }
    if (control.startsWith(QStringLiteral("edit "))) {
      if (!session->hasGoal) {
        toast(QStringLiteral("No goal is currently set to edit."), true);
        return;
      }
      Goal goal = session->goal;
      goal.objective = arg.mid(5).trimmed().left(4000);
      store_->updateGoal(session->id, goal);
      updateGoalBar();
      toast(QStringLiteral("Goal objective updated"));
      return;
    }
    if (session->hasGoal && session->goal.phase != QStringLiteral("complete")) {
      toast(QStringLiteral("A goal is already %1. Use /goal edit <objective> to change it or /goal clear first.")
                .arg(session->goal.phase),
            true);
      return;
    }
    store_->setGoal(session->id, arg, settings_.maxGoalRounds);
    agent_->setGoalArmed(session->id, true); // direct human creation arms continuation
    updateGoalBar();
    refreshSidebar();
    toast(QStringLiteral("Goal set"));
    return;
  }
  toast(QStringLiteral("Unknown command: ") + command, true);
}

QString MainWindow::transcriptMarkdown(const Session &session) const
{
  QString out = QStringLiteral("# ") + session.title + QStringLiteral("\n\n");
  for (const Message &message : session.messages) {
    if (message.isUser()) {
      if (message.content.trimmed().isEmpty()) continue;
      out += QStringLiteral("## User\n\n") + message.content + QStringLiteral("\n\n");
    } else if (message.isAssistant()) {
      if (!message.reasoning.isEmpty()) {
        out += QStringLiteral("> ") + QString(message.reasoning.left(600)).replace(QLatin1Char('\n'), QStringLiteral("\n> ")) + QStringLiteral("\n\n");
      }
      if (!message.content.isEmpty()) {
        out += QStringLiteral("## Assistant\n\n") + message.content + QStringLiteral("\n\n");
      }
      for (const ToolCall &call : message.toolCalls) {
        out += QStringLiteral("### Tool · ") + call.name + QStringLiteral("\n\n");
        out += QStringLiteral("```json\n") + QString::fromUtf8(QJsonDocument(call.input).toJson(QJsonDocument::Indented)) + QStringLiteral("```\n\n");
        if (!call.output.isEmpty()) {
          out += QStringLiteral("```\n") + call.output.left(8000) + QStringLiteral("\n```\n\n");
        }
      }
    }
  }
  return out;
}

void MainWindow::showTaskMenu(const QPoint &position)
{
  showTaskMenuFor(activeSessionId_, position);
}

void MainWindow::showTaskMenuFor(const QString &sessionId, const QPoint &position)
{
  Session *session = store_->find(sessionId);
  if (!session) return;
  int childCount = 0;
  for (const Session &candidate : store_->sessions()) {
    if (candidate.id != sessionId
        && candidate.extra.value(QStringLiteral("subagentParent")).toString() == sessionId) {
      ++childCount;
    }
  }

  // Glass context menu (Glisse-style): same task actions as the old QMenu —
  // Pin/Unpin, Rename, Fork, Copy transcript, Subagents, Revert, Clear,
  // Delete, Export — with icons, a spring open animation and a sliding
  // violet hover pill. Handlers runTaskMenuAction() below.
  if (glassTaskMenu_) glassTaskMenu_->deleteLater();
  auto *menu = new ContextMenu(this);
  glassTaskMenu_ = menu;
  connect(menu, &ContextMenu::openChanged, this, [this, menu](bool open) {
    if (!open) {
      if (glassTaskMenu_ == menu) glassTaskMenu_ = nullptr;
      menu->deleteLater();
    }
  });
  const auto makeItem = [this, menu, sessionId](const QString &label, const QString &icon,
                                                TaskMenuAction action, bool destructive = false) {
    GlassMenuItem item;
    item.label = label;
    item.destructive = destructive;
    if (!icon.isEmpty()) {
      item.icon = QIcon(iconPixmap(icon, 16,
                                   destructive ? theme().danger : theme().textSecondary,
                                   menu->devicePixelRatioF()));
    }
    item.onSelect = [this, sessionId, action] { runTaskMenuAction(sessionId, action); };
    return item;
  };

  QVector<GlassMenuItem> items;
  items.append(makeItem(session->pinned ? QStringLiteral("Unpin task")
                                        : QStringLiteral("Pin task"),
                        QStringLiteral("pin"), TaskMenuAction::Pin));
  items.append(makeItem(QStringLiteral("Rename task…"), QStringLiteral("edit"),
                        TaskMenuAction::Rename));
  items.append(makeItem(QStringLiteral("Fork task"), QStringLiteral("split"),
                        TaskMenuAction::Fork));
  items.append(makeItem(QStringLiteral("Copy transcript"), QStringLiteral("copy"),
                        TaskMenuAction::Copy));
  items.append(GlassMenuItem::separator());
  if (childCount > 0) {
    items.append(makeItem(QStringLiteral("Subagents (%1)…").arg(childCount),
                          QStringLiteral("bot"), TaskMenuAction::Subagents));
  }
  items.append(makeItem(QStringLiteral("Revert last exchange"), QStringLiteral("undo"),
                        TaskMenuAction::Rewind));
  items.append(makeItem(QStringLiteral("Clear conversation"), QStringLiteral("close"),
                        TaskMenuAction::Clear));
  items.append(makeItem(QStringLiteral("Delete task"), QStringLiteral("trash"),
                        TaskMenuAction::Delete, true));
  items.append(GlassMenuItem::separator());
  items.append(makeItem(QStringLiteral("Export markdown…"), QStringLiteral("download"),
                        TaskMenuAction::Export));
  menu->setItems(items);
  menu->setMenuLabel(QStringLiteral("Task"));
  menu->openAt(position);
}

// Glass confirmation for destructive deletes (replaces the native
// QMessageBox): scrim + blurred glass card over the window, Cancel gets
// initial focus, Escape/outside-click cancel. Blocks in a nested event
// loop until answered, mirroring QMessageBox::question semantics.
bool MainWindow::confirmDeleteTask(const QString &taskTitle)
{
  return confirmGlassAction(
      QStringLiteral("Delete task"),
      taskTitle.trimmed().isEmpty()
          ? QStringLiteral("Delete this task and its history? This can't be undone.")
          : QStringLiteral("Delete \"%1\" and its history? This can't be undone.").arg(taskTitle),
      QStringLiteral("Delete"), true);
}

bool MainWindow::confirmGlassAction(const QString &title, const QString &desc,
                                    const QString &confirmLabel, bool destructive)
{
  auto *dialog = new GlassDialog(centralWidget());
  dialog->setTitle(title);
  dialog->setDescription(desc);
  auto *cancel = new GlassButton(QStringLiteral("Cancel"), dialog);
  auto *del = new GlassButton(confirmLabel, dialog);
  del->setDestructive(destructive);
  dialog->setActions({cancel, del});
  dialog->setControlled(true);
  connect(dialog, &GlassDialog::openChangeRequested, dialog, &GlassDialog::setOpen);

  bool confirmed = false;
  connect(cancel, &QAbstractButton::clicked, dialog, [dialog] { dialog->setOpen(false); });
  connect(del, &QAbstractButton::clicked, dialog, [dialog, &confirmed] {
    confirmed = true;
    dialog->setOpen(false);
  });

  QEventLoop loop;
  connect(dialog, &GlassDialog::openChanged, &loop, [&loop](bool open) {
    // openChanged fires at close-animation start; let the 130ms close
    // animation finish before unwinding so it stays visible.
    if (!open) QTimer::singleShot(170, &loop, &QEventLoop::quit);
  });
  connect(dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
  dialog->setOpen(true);
  loop.exec();
  dialog->deleteLater();
  return confirmed;
}

void MainWindow::runTaskMenuAction(const QString &sessionId, TaskMenuAction action)
{
  Session *session = store_->find(sessionId);
  if (!session) return;
  QVector<const Session *> children;
  for (const Session &candidate : store_->sessions()) {
    if (candidate.id != sessionId
        && candidate.extra.value(QStringLiteral("subagentParent")).toString() == sessionId) {
      children.append(&candidate);
    }
  }
  std::sort(children.begin(), children.end(), [](const Session *a, const Session *b) {
    return a->updatedAt > b->updatedAt;
  });
  switch (action) {
  case TaskMenuAction::Pin: {
    session->pinned = !session->pinned;
    store_->save();
    if (ChatView *view = owningChatView(sessionId)) view->updateHeaderForSelf();
    refreshTask();
    refreshSidebar();
  } break;
  case TaskMenuAction::Rename: {
    bool ok = false;
    const QString title = glassGetText(this, QStringLiteral("Rename task"),
                                       QStringLiteral("Title"), session->title, &ok);
    if (!ok || title.trimmed().isEmpty()) return;
    session->title = title.trimmed().left(60);
    store_->save();
    if (ChatView *view = owningChatView(sessionId)) view->updateHeaderForSelf();
    setSessionTitle(sessionId, session->title);
    refreshTask();
    refreshSidebar();
  } break;
  case TaskMenuAction::Fork: {
    if (Session *created = store_->forkSession(sessionId)) {
      refreshSidebar();
      toast(QStringLiteral("Forked task created: %1").arg(created->title));
    } else {
      toast(QStringLiteral("Could not fork this task"), true);
    }
  } break;
  case TaskMenuAction::Copy: {
    QApplication::clipboard()->setText(transcriptMarkdown(*session));
    toast(QStringLiteral("Transcript copied"));
  } break;
  case TaskMenuAction::Subagents: {
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Subagents"));
    dialog.resize(820, 560);
    auto *column = new QVBoxLayout(&dialog);
    auto *layout = new QHBoxLayout();
    column->addLayout(layout, 1);
    auto *list = new QListWidget(&dialog);
    list->setFixedWidth(260);
    auto *detail = new QTextBrowser(&dialog);
    layout->addWidget(list);
    layout->addWidget(detail, 1);
    QString openChildId;
    auto *openButton = new QPushButton(QStringLiteral("Open subagent thread"), &dialog);
    connect(openButton, &QPushButton::clicked, &dialog, [&dialog, &openChildId, list] {
      if (QListWidgetItem *item = list->currentItem()) {
        openChildId = item->data(Qt::UserRole).toString();
        dialog.accept();
      }
    });
    connect(list, &QListWidget::itemDoubleClicked, &dialog,
            [&dialog, &openChildId](QListWidgetItem *item) {
              openChildId = item->data(Qt::UserRole).toString();
              dialog.accept();
            });
    column->addWidget(openButton, 0, Qt::AlignRight);
    for (const Session *child : children) {
      const QString label = (child->title.isEmpty() ? child->id.left(8) : child->title)
          + (agent_->isRunning(child->id) ? QStringLiteral(" · running") : QString())
          + QStringLiteral(" · ") + modeLabel(child->mode);
      auto *item = new QListWidgetItem(label, list);
      item->setData(Qt::UserRole, child->id);
    }
    connect(list, &QListWidget::currentRowChanged, this, [this, list, detail](int row) {
      QListWidgetItem *item = list->item(row);
      if (!item) return;
      if (Session *child = store_->find(item->data(Qt::UserRole).toString())) {
        detail->setMarkdown(transcriptMarkdown(*child));
      }
    });
    if (list->count() > 0) list->setCurrentRow(0);
    dialog.exec();
    if (!openChildId.isEmpty()) openSession(openChildId);
  } break;
  case TaskMenuAction::Rewind: {
    if (agent_->isRunning(session->id)) {
      toast(QStringLiteral("Stop the running response before reverting."), true);
      return;
    }
    const int removed = store_->revertLastExchange(session->id);
    toast(removed > 0
              ? QStringLiteral("Reverted last exchange: %1 message(s) removed, files restored. "
                               "Your last message is ready to resend.")
                    .arg(removed)
              : QStringLiteral("Nothing to revert: no completed exchange in this task."),
          removed == 0);
    refreshViewForSession(session->id);
    refreshTask();
    refreshSidebar();
  } break;
  case TaskMenuAction::Clear: {
    clearSession(session->id);
  } break;
  case TaskMenuAction::Delete: {
    if (!confirmDeleteTask(session->title)) return;
    const QString id = session->id;
    removeSessionCascade(id);
    store_->save();
    refreshSidebar();
  } break;
  case TaskMenuAction::Export: {
    const QString exportRoot = session->workspace.isEmpty() ? workspace_.root() : session->workspace;
    const QString suggested = QDir(exportRoot).filePath(
        (session->title.isEmpty() ? QStringLiteral("task") : session->title) + QStringLiteral(".md"));
    const QString file = QFileDialog::getSaveFileName(this, QStringLiteral("Export transcript"), suggested,
                                                      QStringLiteral("Markdown (*.md)"));
    if (file.isEmpty()) return;
    QFile handle(file);
    if (!handle.open(QIODevice::WriteOnly)) {
      toast(QStringLiteral("Could not write the file"), true);
      return;
    }
    const QByteArray bytes = transcriptMarkdown(*session).toUtf8();
    if (handle.write(bytes) != bytes.size()) {
      toast(QStringLiteral("Could not write the file"), true);
      return;
    }
    toast(QStringLiteral("Transcript exported"));
  } break;
  }
}

void MainWindow::openFile(const QString &relativePath)
{
  const QString absolute = workspace_.resolve(relativePath);
  if (absolute.isEmpty()) return;
  if (!QFileInfo(absolute).isFile()) return;
  // Ensure the context panel is visible and sized before showing the file,
  // openFilePath always lands in a visible pane.
  if (context_ && !context_->isVisible()) context_->show();
  context_->showFile(absolute);
  if (context_) applyPanelWidths();
  const QString relative = QDir(workspace_.root()).relativeFilePath(absolute);
  recentFiles_.removeAll(relative);
  recentFiles_.prepend(relative);
  while (recentFiles_.size() > 20) recentFiles_.removeLast();
}

void MainWindow::openChatPath(const QString &path)
{
  if (path.isEmpty()) return;
  if (!workspace_.resolve(path).isEmpty()) {
    openFile(path);
    return;
  }
  const QFileInfo info(path);
  if (!info.exists() || !info.isFile()) {
    toast(QStringLiteral("Could not open %1").arg(QFileInfo(path).fileName()), true);
    return;
  }
  // Outside the workspace (an attachment materialized in the temp dir): the
  // context panel previews it directly.
  context_->showFile(info.absoluteFilePath());
}

void MainWindow::loadAutomations()
{
  if (serviceClient_ && serviceClient_->isConnected()) {
    serviceClient_->request(QStringLiteral("schedule_list"), {},
                            [this](bool ok, const QJsonObject &reply) {
      if (!ok || !reply.value(QStringLiteral("ok")).toBool()) return;
      usingServiceSchedules_ = true;
      automations_ = QJsonArray();
      for (const QJsonValue &value : reply.value(QStringLiteral("result")).toObject()
                                          .value(QStringLiteral("schedules")).toArray()) {
        const QJsonObject row = value.toObject();
        automations_.append(QJsonObject{
            {QStringLiteral("id"), row.value(QStringLiteral("id"))},
            {QStringLiteral("name"), row.value(QStringLiteral("name"))},
            {QStringLiteral("prompt"), row.value(QStringLiteral("prompt"))},
            {QStringLiteral("project"), row.value(QStringLiteral("project"))},
            {QStringLiteral("schedule"), row.value(QStringLiteral("schedule"))},
            {QStringLiteral("enabled"), row.value(QStringLiteral("enabled")).toInt() != 0},
            {QStringLiteral("check_command"), row.value(QStringLiteral("check_command"))},
            {QStringLiteral("time_limit_sec"), row.value(QStringLiteral("time_limit_sec"))},
            {QStringLiteral("deliver"), row.value(QStringLiteral("deliver"))},
            {QStringLiteral("lastRun"), row.value(QStringLiteral("last_run"))},
            {QStringLiteral("nextRun"), row.value(QStringLiteral("next_run"))},
            {QStringLiteral("service"), true}});
      }
      refreshAutomations();
    });
    return;
  }
  usingServiceSchedules_ = false;
  automations_ = QJsonArray();
  QFile file(paths::automationsFile());
  if (file.open(QIODevice::ReadOnly)) {
    automations_ = QJsonDocument::fromJson(file.readAll()).object()
                       .value(QStringLiteral("automations")).toArray();
  }
  refreshAutomations();
}

void MainWindow::saveAutomations()
{
  if (usingServiceSchedules_ && serviceClient_ && serviceClient_->isConnected()) return;
  QDir().mkpath(paths::userDataDir());
  const QJsonObject root{{QStringLiteral("automations"), automations_}};
  writeJsonFile(paths::automationsFile(), root);
}

void MainWindow::refreshAutomations()
{
  if (!sidebar_) return;
  QVector<AutomationSummary> summaries;
  for (const QJsonValue &value : automations_) {
    const QJsonObject item = value.toObject();
    summaries.append(AutomationSummary{
        item.value(QStringLiteral("id")).toString(),
        item.value(QStringLiteral("name")).toString(QStringLiteral("Untitled automation")),
        item.value(QStringLiteral("schedule")).toString(QStringLiteral("manual")),
        item.value(QStringLiteral("enabled")).toBool(true),
        qint64(item.value(QStringLiteral("lastRun")).toDouble(0))});
  }
  sidebar_->setAutomations(summaries);
}

void MainWindow::newAutomation()
{
  editAutomation(QString());
}

void MainWindow::editAutomation(const QString &id)
{
  QJsonObject existing;
  int index = -1;
  for (int i = 0; i < automations_.size(); ++i) {
    if (automations_[i].toObject().value(QStringLiteral("id")).toString() == id) {
      existing = automations_[i].toObject();
      index = i;
      break;
    }
  }
  auto *editor = new AutomationEditor(existing, centralWidget());
  editor->onSave = [this, editor, index](const QJsonObject &record, bool run) {
    if (serviceClient_ && serviceClient_->isConnected()) {
      QJsonObject payload = record;
      if (payload.value(QStringLiteral("id")).toString().isEmpty())
        payload.remove(QStringLiteral("id"));
      if (payload.value(QStringLiteral("project")).toString().isEmpty())
        payload[QStringLiteral("project")] = workspace_.root();
      payload[QStringLiteral("enabled")] = payload.value(QStringLiteral("enabled")).toBool(true) ? 1 : 0;
      payload[QStringLiteral("time_limit_sec")] = payload.value(QStringLiteral("time_limit_sec")).toInt();
      payload.remove(QStringLiteral("service"));
      serviceClient_->request(QStringLiteral("schedule_save"), payload,
                              [this, editor, run](bool ok, const QJsonObject &reply) {
        if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
          toast(QStringLiteral("Could not save the automation"), true);
          return;
        }
        const QString savedId = reply.value(QStringLiteral("result")).toObject()
                                    .value(QStringLiteral("schedule")).toObject()
                                    .value(QStringLiteral("id")).toString();
        loadAutomations();
        editor->deleteLater();
        if (run && serviceClient_ && serviceClient_->isConnected())
          serviceClient_->request(QStringLiteral("schedule_run"),
                                  QJsonObject{{QStringLiteral("id"), savedId}}, nullptr);
        toast(QStringLiteral("Automation saved"));
      });
      return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QJsonObject saved = record;
    if (index >= 0) {
      saved[QStringLiteral("updatedAt")] = double(now);
      automations_[index] = saved;
    } else {
      saved[QStringLiteral("id")] = uuid();
      saved[QStringLiteral("lastRun")] = QJsonValue(QJsonValue::Null);
      saved[QStringLiteral("createdAt")] = double(now);
      saved[QStringLiteral("updatedAt")] = double(now);
      automations_.prepend(saved);
    }
    saveAutomations();
    refreshAutomations();
    const QString savedId = saved.value(QStringLiteral("id")).toString();
    editor->deleteLater();
    if (run) runAutomation(savedId);
  };
  editor->onDelete = [this, editor, id] {
    if (id.isEmpty()) {
      editor->deleteLater();
      return;
    }
    if (!glassConfirm(this, QStringLiteral("Delete automation?"),
                      QStringLiteral("Saved runs are not affected."),
                      QStringLiteral("Delete"), true)) {
      return;
    }
    deleteAutomation(id);
    editor->deleteLater();
  };
  editor->show();
  editor->raise();
  editor->setFocus();
}

void MainWindow::runAutomation(const QString &id)
{
  if (serviceClient_ && serviceClient_->isConnected() && usingServiceSchedules_) {
    serviceClient_->request(QStringLiteral("schedule_run"), QJsonObject{{QStringLiteral("id"), id}},
                            [this](bool ok, const QJsonObject &reply) {
      if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
        toast(QStringLiteral("Could not start the automation"), true);
        return;
      }
      toast(QStringLiteral("Automation started in the background — see Inbox"));
      refreshInbox(inboxFilter_, inboxPanel_ && inboxPanel_->isVisible());
    });
    return;
  }
  QJsonObject item;
  for (const QJsonValue &value : automations_) {
    if (value.toObject().value(QStringLiteral("id")).toString() == id) item = value.toObject();
  }
  const QString prompt = item.value(QStringLiteral("prompt")).toString();
  if (prompt.trimmed().isEmpty()) {
    toast(QStringLiteral("This automation has no prompt"), true);
    return;
  }
  if (!ensureModelReady()) return;
  const QString name = item.value(QStringLiteral("name")).toString(QStringLiteral("Automation"));
  const QString sessionId = store_->create(name, workspace_.root(), QStringLiteral("agent"),
                                          settings_.model).id;
  openSession(sessionId);
  startTurn(sessionId, prompt, QStringLiteral("agent"), QJsonArray());
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  for (int i = 0; i < automations_.size(); ++i) {
    QJsonObject entry = automations_[i].toObject();
    if (entry.value(QStringLiteral("id")).toString() != id) continue;
    entry[QStringLiteral("lastRun")] = double(now);
    automations_[i] = entry;
    break;
  }
  saveAutomations();
  refreshAutomations();
}

void MainWindow::toggleAutomation(const QString &id)
{
  if (serviceClient_ && serviceClient_->isConnected() && usingServiceSchedules_) {
    serviceClient_->request(QStringLiteral("schedule_toggle"), QJsonObject{{QStringLiteral("id"), id}},
                            [this](bool, const QJsonObject &) { loadAutomations(); });
    return;
  }
  for (int i = 0; i < automations_.size(); ++i) {
    QJsonObject entry = automations_[i].toObject();
    if (entry.value(QStringLiteral("id")).toString() != id) continue;
    entry[QStringLiteral("enabled")] = !entry.value(QStringLiteral("enabled")).toBool(true);
    entry[QStringLiteral("updatedAt")] = double(QDateTime::currentMSecsSinceEpoch());
    automations_[i] = entry;
    break;
  }
  saveAutomations();
  refreshAutomations();
}

void MainWindow::deleteAutomation(const QString &id)
{
  if (serviceClient_ && serviceClient_->isConnected() && usingServiceSchedules_) {
    serviceClient_->request(QStringLiteral("schedule_delete"), QJsonObject{{QStringLiteral("id"), id}},
                            [this](bool, const QJsonObject &) { loadAutomations(); });
    return;
  }
  QJsonArray kept;
  for (const QJsonValue &value : automations_) {
    if (value.toObject().value(QStringLiteral("id")).toString() != id) kept.append(value);
  }
  automations_ = kept;
  saveAutomations();
  refreshAutomations();
}

bool MainWindow::automationDue(const QJsonObject &item, const QDateTime &now) const
{
  if (!item.value(QStringLiteral("enabled")).toBool(true)) return false;
  const QString schedule = item.value(QStringLiteral("schedule")).toString().trimmed().toLower();
  if (schedule.isEmpty() || schedule == QStringLiteral("manual")) return false;
  const qint64 lastRun = qint64(item.value(QStringLiteral("lastRun")).toDouble(0));
  // Never run automatically before the first run: the user starts it once.
  if (lastRun <= 0) return false;
  if (schedule == QStringLiteral("hourly")) return now.toMSecsSinceEpoch() - lastRun >= 60LL * 60 * 1000;
  if (schedule == QStringLiteral("daily")) return now.toMSecsSinceEpoch() - lastRun >= 24LL * 60 * 60 * 1000;
  if (schedule == QStringLiteral("weekly")) return now.toMSecsSinceEpoch() - lastRun >= 7LL * 24 * 60 * 60 * 1000;
  if (schedule.startsWith(QStringLiteral("every "))) {
    QString rest = schedule.mid(6).trimmed();
    rest.remove(QStringLiteral("minutes"));
    rest.remove(QStringLiteral("minute"));
    rest.remove(QStringLiteral("min"));
    rest.remove(QLatin1Char('m'));
    rest = rest.trimmed();
    bool ok = false;
    const int minutes = rest.toInt(&ok);
    if (!ok || minutes <= 0) return false;
    return now.toMSecsSinceEpoch() - lastRun >= qint64(minutes) * 60 * 1000;
  }
  if (schedule.startsWith(QStringLiteral("daily "))) {
    const QStringList parts = schedule.mid(6).trimmed().split(QLatin1Char(':'));
    if (parts.size() != 2) return false;
    bool hourOk = false;
    bool minuteOk = false;
    const int hour = parts[0].toInt(&hourOk);
    const int minute = parts[1].toInt(&minuteOk);
    if (!hourOk || !minuteOk) return false;
    if (now.time().hour() != hour || now.time().minute() != minute) return false;
    return now.toMSecsSinceEpoch() - lastRun >= 60 * 1000;
  }
  return false;
}

void MainWindow::updatePermissions(bool read, bool write, bool commands)
{
  settings_.permissionRead = read;
  settings_.permissionWrite = write;
  settings_.permissionCommands = commands;
  saveSettings();
  if (taskComposer_) taskComposer_->setPermissions(read, write, commands);
  if (home_ && home_->composer()) home_->composer()->setPermissions(read, write, commands);
  toast(QStringLiteral("Access updated"));
}

void MainWindow::selectModel(const QString &model)
{
  if (model.trimmed().isEmpty() || model == settings_.model) return;
  settings_.model = model.trimmed();
  settings_.recentModels.removeAll(settings_.model);
  settings_.recentModels.prepend(settings_.model);
  while (settings_.recentModels.size() > 8) settings_.recentModels.removeLast();
  saveSettings();
  refreshHome();
  refreshTask();
  toast(QStringLiteral("Model set to ") + settings_.model);
}

void MainWindow::showSettingsTab(const QString &tab)
{
  if (settingsDialog_) {
    settingsDialog_->setTab(tab);
    settingsDialog_->raise();
    settingsDialog_->setFocus();
    return;
  }
  auto *overlay = new SettingsDialog(&settings_, apiKey_, centralWidget(), workspace_.root(), serviceClient_, modelCatalog());
  settingsDialog_ = overlay;
  connect(overlay, &SettingsDialog::mcpAuthRequested, this,
          [this, overlay = QPointer<SettingsDialog>(overlay)](const QString &server) {
            if (!mcp_) return;
            if (!mcp_->servers().contains(server)) {
              toast(QStringLiteral("Save settings first, then sign in to %1.").arg(server), true);
              return;
            }
            if (overlay) overlay->setMcpAuthState(server, QStringLiteral("authorizing"));
            mcp_->authenticateServer(server);
          });
  connect(overlay, &SettingsDialog::mcpServerAddRequested, this,
          [this, overlay = QPointer<SettingsDialog>(overlay)](const QString &server,
                                                             const QJsonObject &config) {
            if (!mcp_) return;
            QJsonObject servers = settings_.mcpServers;
            servers.insert(server, config);
            settings_.mcpServers = servers;
            saveSettings();
            mcp_->setServers(servers);
            const bool oauth = config.value(QStringLiteral("authType")).toString().trimmed().toLower()
                == QStringLiteral("oauth");
            if (overlay)
              overlay->setMcpAuthState(server,
                                       oauth ? QStringLiteral("authorizing")
                                             : QStringLiteral("connecting"));
            if (oauth) mcp_->authenticateServer(server);
          });
  connect(overlay, &SettingsDialog::mcpConnectionTestRequested, this,
          [this, overlay = QPointer<SettingsDialog>(overlay)](const QString &server,
                                                             const QJsonObject &config) {
            if (!mcp_) return;
            mcp_->testConnection(config, server,
                                 [overlay, server](bool ok, const QString &message, int) {
                                   if (overlay) overlay->setMcpTestResult(server, ok, message);
                                 });
          });
  if (mcp_) {
    for (const QString &server : mcp_->serverNames()) {
      overlay->setMcpAuthState(server, mcp_->serverStatus(server), mcp_->serverError(server));
      overlay->setMcpToolCount(server, mcp_->serverToolCount(server));
    }
  }
  overlay->setGeometry(centralWidget()->rect());
  overlay->setTab(tab);
  connect(overlay, &SettingsDialog::cancelled, this,
          [this, guard = QPointer<SettingsDialog>(overlay)] {
    // Theme and background picked in the dialog are previews until Save.
    backdrop::setLook(settings_.backgroundBlur, settings_.backgroundDim);
    backdrop::load(settings_.customBackground);
    ThemeManager::instance().applyCustom(settings_.theme);
    applyApplicationPalette(ThemeManager::instance().theme());
    BackgroundStore::instance().setFromSettings(settings_.backgroundImage, settings_.backgroundDim,
                                                settings_.backgroundFocused);
    applyBackdropToUi();
      settingsDialog_ = nullptr;
    if (guard) guard->deleteLater();
  });
  connect(overlay, &SettingsDialog::customBackgroundChanged, this, [this](const QString &path) {
    // Live preview until Save changes commits the path; Cancel reloads the
    // saved background from settings_.
    if (!themeLoader_ && centralWidget())
      themeLoader_ = new GlisseLoaderOverlay(centralWidget());
    if (themeLoader_ && isVisible()) {
      themeLoader_->showMessage(QStringLiteral("Applying the theme"));
      QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 16);
    }
    if (path.isEmpty() || backdrop::currentPath() != path || !backdrop::active())
      backdrop::load(path);
    ThemeManager::instance().applyCustom(settings_.theme);
    applyBackdropToUi();
    if (themeLoader_) {
      QTimer::singleShot(120, themeLoader_, [this] {
        if (themeLoader_) themeLoader_->fadeOut(220);
      });
    }
  });
  connect(overlay, &SettingsDialog::backgroundLookChanged, this,
          [this](int blurPercent, int dimPercent) {
            backdrop::setLook(blurPercent, dimPercent);
            applyBackdropToUi();
          });
  connect(overlay, &SettingsDialog::saved, this, [this, guard = QPointer<SettingsDialog>(overlay)] {
    if (!guard) return;
    SettingsDialog *dlg = guard;
    const int previousScale = settings_.uiScale;
    dlg->applyTo(&settings_);
    const QString backgroundError = dlg->backgroundError();
    apiKey_ = dlg->apiKey();
    SecretStore::put(QStringLiteral("apiKey"), apiKey_, paths::secretsFile());
    // Hide and close the overlay before applySettings(): switching between
    // the dark and light base themes rebuilds the central widget, which
    // owns the dialog.
    dlg->hide();
    settingsDialog_ = nullptr;
    dlg->deleteLater();
    saveSettings();
    applySettings();
    if (!backgroundError.isEmpty()) {
      toast(QStringLiteral("Background not changed: ") + backgroundError, true);
    } else if (settings_.uiScale != previousScale) {
      toast((settings_.uiScale == 0 ? QStringLiteral("UI scale automatic")
                                    : QStringLiteral("UI scale %1%").arg(settings_.uiScale))
            + QStringLiteral(" - restart LazyCode to apply"));
    } else {
      toast(QStringLiteral("Settings saved"));
    }
  });
  connect(overlay, &SettingsDialog::toastRequested, this,
          [this](const QString &message, bool error) { toast(message, error); });
  connect(overlay, &SettingsDialog::openIntegrationChatRequested, this,
          [this, guard = QPointer<SettingsDialog>(overlay)](const QString &prompt,
                                                           const QString &provider,
                                                           const QString &model) {
            const QString p = provider.trimmed().toLower();
            const QString m = model.trimmed();
            if (!m.isEmpty()) {
              if (p == QStringLiteral("claude")) {
                settings_.agentEngine = QStringLiteral("claude");
                settings_.claudeModel = m;
              } else if (p == QStringLiteral("opencode")) {
                settings_.agentEngine = QStringLiteral("opencode");
                settings_.opencodeModel = m;
              } else if (p == QStringLiteral("antigravity")) {
                settings_.agentEngine = QStringLiteral("antigravity");
                settings_.antigravityModel = m;
              } else {
                settings_.agentEngine = QStringLiteral("local");
                settings_.model = m;
              }
              settings_.modelChosen = true;
              saveSettings();
            }
            if (guard) {
              guard->hide();
              settingsDialog_ = nullptr;
              guard->deleteLater();
            }
            newTask();
            submitFromHome(prompt, QStringLiteral("agent"), QJsonArray());
          });
  connect(overlay, &SettingsDialog::rolesChanged, this, [this] {
    if (agent_ && agent_->swarm()) agent_->swarm()->reloadRoles(workspace_.root());
  });
  connect(overlay, &SettingsDialog::skillsChanged, this, [this] { refreshSlashSkills(); });
  connect(overlay, &SettingsDialog::resetRequested, this, [this, overlay] {
    resetAllSettings(overlay);
  });
  connect(overlay, &SettingsDialog::signOutRequested, this, [this] { signOutAndRestart(); });
  connect(overlay, &SettingsDialog::testConnectionRequested, this,
          [this, overlay](const QString &baseUrl, const QString &key) {
            QPointer<SettingsDialog> guard(overlay);
            fetchEndpointModelsFor(baseUrl, key,
                                   [guard](bool ok, const QStringList &models, const QString &message) {
                                     if (!guard) return;
                                     const QString text = ok
                                         ? (models.isEmpty() ? (message.isEmpty() ? QStringLiteral("Endpoint connected.") : message)
                                                             : QStringLiteral("Connected. Found %1 models.").arg(models.size()))
                                         : (message.isEmpty() ? QStringLiteral("Connection failed.") : message);
                                     guard->setTestResult(ok, models, text);
                                   });
          });
  overlay->show();
  overlay->raise();
  overlay->setFocus();
}

// settings.js resetAll: restore defaults, clear keys, mark onboarding undone.
void MainWindow::resetAllSettings(SettingsDialog *dialog)
{
  settings_ = AppSettings();
  settings_.sanitize();
  apiKey_.clear();
  SecretStore::put(QStringLiteral("apiKey"), QString(), paths::secretsFile());
  saveSettings();
  applySettings();
  refreshHome();
  refreshTask();
  toast(QStringLiteral("Settings reset"));
  if (dialog) dialog->deleteLater();
}

void MainWindow::showSettings()
{
  if (settingsDialog_) {
    settingsDialog_->raise();
    settingsDialog_->setFocus();
    return;
  }
  auto *overlay = new SettingsDialog(&settings_, apiKey_, centralWidget(), workspace_.root(), serviceClient_, modelCatalog());
  settingsDialog_ = overlay;
  connect(overlay, &SettingsDialog::mcpAuthRequested, this,
          [this, overlay = QPointer<SettingsDialog>(overlay)](const QString &server) {
            if (!mcp_) return;
            if (!mcp_->servers().contains(server)) {
              toast(QStringLiteral("Save settings first, then sign in to %1.").arg(server), true);
              return;
            }
            if (overlay) overlay->setMcpAuthState(server, QStringLiteral("authorizing"));
            mcp_->authenticateServer(server);
          });
  connect(overlay, &SettingsDialog::mcpServerAddRequested, this,
          [this, overlay = QPointer<SettingsDialog>(overlay)](const QString &server,
                                                             const QJsonObject &config) {
            if (!mcp_) return;
            QJsonObject servers = settings_.mcpServers;
            servers.insert(server, config);
            settings_.mcpServers = servers;
            saveSettings();
            mcp_->setServers(servers);
            const bool oauth = config.value(QStringLiteral("authType")).toString().trimmed().toLower()
                == QStringLiteral("oauth");
            if (overlay)
              overlay->setMcpAuthState(server,
                                       oauth ? QStringLiteral("authorizing")
                                             : QStringLiteral("connecting"));
            if (oauth) mcp_->authenticateServer(server);
          });
  connect(overlay, &SettingsDialog::mcpConnectionTestRequested, this,
          [this, overlay = QPointer<SettingsDialog>(overlay)](const QString &server,
                                                             const QJsonObject &config) {
            if (!mcp_) return;
            mcp_->testConnection(config, server,
                                 [overlay, server](bool ok, const QString &message, int) {
                                   if (overlay) overlay->setMcpTestResult(server, ok, message);
                                 });
          });
  if (mcp_) {
    for (const QString &server : mcp_->serverNames()) {
      overlay->setMcpAuthState(server, mcp_->serverStatus(server), mcp_->serverError(server));
      overlay->setMcpToolCount(server, mcp_->serverToolCount(server));
    }
  }
  overlay->setGeometry(centralWidget()->rect());
  connect(overlay, &SettingsDialog::cancelled, this,
          [this, guard = QPointer<SettingsDialog>(overlay)] {
    // Theme and background picked in the dialog are previews until Save.
    backdrop::setLook(settings_.backgroundBlur, settings_.backgroundDim);
    backdrop::load(settings_.customBackground);
    ThemeManager::instance().applyCustom(settings_.theme);
    applyApplicationPalette(ThemeManager::instance().theme());
    BackgroundStore::instance().setFromSettings(settings_.backgroundImage, settings_.backgroundDim,
                                                settings_.backgroundFocused);
    applyBackdropToUi();
      settingsDialog_ = nullptr;
    if (guard) guard->deleteLater();
  });
  connect(overlay, &SettingsDialog::customBackgroundChanged, this, [this](const QString &path) {
    // Live preview until Save changes commits the path; Cancel reloads the
    // saved background from settings_.
    if (!themeLoader_ && centralWidget())
      themeLoader_ = new GlisseLoaderOverlay(centralWidget());
    if (themeLoader_ && isVisible()) {
      themeLoader_->showMessage(QStringLiteral("Applying the theme"));
      QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 16);
    }
    if (path.isEmpty() || backdrop::currentPath() != path || !backdrop::active())
      backdrop::load(path);
    ThemeManager::instance().applyCustom(settings_.theme);
    applyBackdropToUi();
    if (themeLoader_) {
      QTimer::singleShot(120, themeLoader_, [this] {
        if (themeLoader_) themeLoader_->fadeOut(220);
      });
    }
  });
  connect(overlay, &SettingsDialog::backgroundLookChanged, this,
          [this](int blurPercent, int dimPercent) {
            backdrop::setLook(blurPercent, dimPercent);
            applyBackdropToUi();
          });
  connect(overlay, &SettingsDialog::saved, this, [this, guard = QPointer<SettingsDialog>(overlay)] {
    if (!guard) return;
    SettingsDialog *dlg = guard;
    const int previousScale = settings_.uiScale;
    dlg->applyTo(&settings_);
    const QString backgroundError = dlg->backgroundError();
    apiKey_ = dlg->apiKey();
    SecretStore::put(QStringLiteral("apiKey"), apiKey_, paths::secretsFile());
    // Hide and close the overlay before applySettings(): switching between
    // the dark and light base themes rebuilds the central widget, which
    // owns the dialog.
    dlg->hide();
    settingsDialog_ = nullptr;
    dlg->deleteLater();
    saveSettings();
    applySettings();
    if (!backgroundError.isEmpty()) {
      toast(QStringLiteral("Background not changed: ") + backgroundError, true);
    } else if (settings_.uiScale != previousScale) {
      toast((settings_.uiScale == 0 ? QStringLiteral("UI scale automatic")
                                    : QStringLiteral("UI scale %1%").arg(settings_.uiScale))
            + QStringLiteral(" - restart LazyCode to apply"));
    } else {
      toast(QStringLiteral("Settings saved"));
    }
  });
  connect(overlay, &SettingsDialog::toastRequested, this,
          [this](const QString &message, bool error) { toast(message, error); });
  connect(overlay, &SettingsDialog::openIntegrationChatRequested, this,
          [this, guard = QPointer<SettingsDialog>(overlay)](const QString &prompt,
                                                           const QString &provider,
                                                           const QString &model) {
            const QString p = provider.trimmed().toLower();
            const QString m = model.trimmed();
            if (!m.isEmpty()) {
              if (p == QStringLiteral("claude")) {
                settings_.agentEngine = QStringLiteral("claude");
                settings_.claudeModel = m;
              } else if (p == QStringLiteral("opencode")) {
                settings_.agentEngine = QStringLiteral("opencode");
                settings_.opencodeModel = m;
              } else if (p == QStringLiteral("antigravity")) {
                settings_.agentEngine = QStringLiteral("antigravity");
                settings_.antigravityModel = m;
              } else {
                settings_.agentEngine = QStringLiteral("local");
                settings_.model = m;
              }
              settings_.modelChosen = true;
              saveSettings();
            }
            if (guard) {
              guard->hide();
              settingsDialog_ = nullptr;
              guard->deleteLater();
            }
            newTask();
            submitFromHome(prompt, QStringLiteral("agent"), QJsonArray());
          });
  connect(overlay, &SettingsDialog::rolesChanged, this, [this] {
    if (agent_ && agent_->swarm()) agent_->swarm()->reloadRoles(workspace_.root());
  });
  connect(overlay, &SettingsDialog::skillsChanged, this, [this] { refreshSlashSkills(); });
  connect(overlay, &SettingsDialog::resetRequested, this, [this, overlay] {
    resetAllSettings(overlay);
  });
  connect(overlay, &SettingsDialog::signOutRequested, this, [this] { signOutAndRestart(); });
  connect(overlay, &SettingsDialog::testConnectionRequested, this,
          [this, overlay](const QString &baseUrl, const QString &key) {
            QPointer<SettingsDialog> guard(overlay);
            fetchEndpointModelsFor(baseUrl, key,
                                   [guard](bool ok, const QStringList &models, const QString &message) {
                                     if (!guard) return;
                                     const QString text = ok
                                         ? (models.isEmpty() ? (message.isEmpty() ? QStringLiteral("Endpoint connected.") : message)
                                                             : QStringLiteral("Connected. Found %1 models.").arg(models.size()))
                                         : (message.isEmpty() ? QStringLiteral("Connection failed.") : message);
                                     guard->setTestResult(ok, models, text);
                                   });
          });
  overlay->show();
  overlay->raise();
  overlay->setFocus();
}

void MainWindow::showPalette()
{
  // app.js paletteCommands: same labels, groups, hints and shortcuts.
  QVector<CommandPalette::Command> commands{
      {QStringLiteral("plus"), QStringLiteral("New task"), QStringLiteral("Tasks"),
       QStringLiteral("Start a fresh conversation"), QStringLiteral("Ctrl N"), QString(),
       [this] { newTask(); }},
      {QStringLiteral("folder"), QStringLiteral("Open project folder…"), QStringLiteral("Project"),
       workspace_.root().isEmpty() ? QStringLiteral("Choose a folder")
                                   : QFileInfo(workspace_.root()).fileName(),
       QStringLiteral("Ctrl O"), QString(), [this] { openProject(); }},
      {QStringLiteral("plus"), QStringLiteral("Add workspace folder…"), QStringLiteral("Project"),
       QStringLiteral("Register another folder as a workspace"), QString(), QString(),
       [this] { addWorkspace(); }},
  };
  if (!workspace_.root().isEmpty()) {
    commands.append({QStringLiteral("files"), QStringLiteral("Show project files"), QStringLiteral("Project"),
                     QString(), QString(), QString(),
                     [this] {
                       if (sidebar_) {
                         sidebar_->setCollapsed(false);
                         sidebar_->setView(QStringLiteral("files"));
                         sidebar_->refreshFiles();
                       }
                     }});
  }
  commands.append({QStringLiteral("bolt"), QStringLiteral("Show automations"), QStringLiteral("Project"),
                   QString(), QString(), QString(),
                   [this] {
                     if (sidebar_) {
                       sidebar_->setCollapsed(false);
                       sidebar_->setView(QStringLiteral("automations"));
                     }
                   }});
  commands.append({QStringLiteral("save"), QStringLiteral("Save active file"), QStringLiteral("Editor"),
                   QString(), QStringLiteral("Ctrl S"), QString(),
                   [this] {
                     if (context_) static_cast<ContextPanel *>(context_)->saveActiveFile();
                   }});
  commands.append({QStringLiteral("split"), QStringLiteral("Split editor / diff"), QStringLiteral("Editor"),
                   QString(), QString(), QString(),
                   [this] {
                     if (context_) static_cast<ContextPanel *>(context_)->toggleSplit();
                   }});
  commands.append({QStringLiteral("monitor"), QStringLiteral("Toggle live preview"), QStringLiteral("View"),
                   QStringLiteral("Chromium preview docked on the right"), QString(), QString(),
                   [this] { togglePreview(); }});
  commands.append({QStringLiteral("terminal"), QStringLiteral("Toggle terminal"), QStringLiteral("View"),
                   QString(), QStringLiteral("Ctrl `"), QString(), [this] { toggleTerminal(); }});
  commands.append({QStringLiteral("moon"), QStringLiteral("Toggle dark theme"), QStringLiteral("View"),
                   QString(), QStringLiteral("Ctrl Shift T"), QString(), [this] { toggleDarkTheme(); }});
  commands.append({QStringLiteral("sidebar"), QStringLiteral("Toggle sidebar"), QStringLiteral("View"),
                   QString(), QStringLiteral("Ctrl B"), QString(),
                   [this] { sidebar_->setCollapsed(!sidebar_->isCollapsed()); }});
  commands.append({QStringLiteral("diff"), QStringLiteral("Open changed files"), QStringLiteral("View"),
                   QString(), QStringLiteral("Ctrl Shift G"), QString(),
                   [this] { showEnvironmentPanel(); }});
  commands.append({QStringLiteral("settings"), QStringLiteral("Settings…"), QStringLiteral("Application"),
                   QString(), QStringLiteral("Ctrl ,"), QString(), [this] { showSettings(); }});
  commands.append({QStringLiteral("cpu"), QStringLiteral("Connect a model…"), QStringLiteral("Application"),
                   QString(), QString(), QString(), [this] { showSettingsTab(QStringLiteral("models")); }});
  commands.append({QStringLiteral("info"), QStringLiteral("About this build"), QStringLiteral("Application"),
                   QString(), QString(), QString(), [this] { showSettingsTab(QStringLiteral("about")); }});
  commands.append({QStringLiteral("grid"), QStringLiteral("Usage dashboard…"), QStringLiteral("Application"),
                   QString(), QString(), QString(), [this] { showUsage(); }});
  commands.append({QStringLiteral("file"), QStringLiteral("Go to file…"), QStringLiteral("Project"),
                   QString(), QStringLiteral("Ctrl P"), QStringLiteral("quick open"),
                   [this] { showQuickOpen(); }});

  // app.js paletteDynamic: recent tasks, then recent files or a name search.
  auto provider = [this](const QString &query) {
    QVector<CommandPalette::Command> items;
    const QString term = query.trimmed();
    const QString lower = term.toLower();
    int sessionCount = 0;
    if (store_) {
      for (Session *session : store_->ordered()) {
        if (sessionCount >= 8) break;
        if (session->archived) continue;
        if (!lower.isEmpty() && !session->title.toLower().contains(lower)) continue;
        const QString id = session->id;
        items.append({QStringLiteral("chat"), session->title, QStringLiteral("Tasks"),
                      QStringLiteral("Open task · ") + modeLabel(session->mode), QString(), QString(),
                      [this, id] { openSession(id); }});
        ++sessionCount;
      }
    }
    const QString root = workspace_.root();
    if (!root.isEmpty() && QFileInfo(root).isDir()) {
      if (term.isEmpty()) {
        for (const QString &rel : recentFiles_) {
          items.append({QStringLiteral("file"), rel, QStringLiteral("Files"),
                        QStringLiteral("Recent file"), QString(), QString(),
                        [this, rel] { openFile(rel); }});
        }
      } else {
        // Cache the tree traversal (10s TTL): the provider runs per
        // keystroke and re-walking up to 6000 entries each time stalled
        // typing in the palette.
        static thread_local QHash<QString, QPair<qint64, QStringList>> fileCache;
        const qint64 now = nowMs();
        const auto cached = fileCache.constFind(root);
        if (cached == fileCache.constEnd() || now - cached.value().first >= 10000) {
          static const QSet<QString> skip{QStringLiteral(".git"), QStringLiteral("node_modules"),
                                          QStringLiteral("build"), QStringLiteral(".cache"),
                                          QStringLiteral("dist"), QStringLiteral("target")};
          QStringList rels;
          int scanned = 0;
          QDirIterator it(root, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
          while (it.hasNext() && scanned < 6000) {
            const QString path = it.next();
            ++scanned;
            const QString rel = QDir(root).relativeFilePath(path);
            bool skipped = false;
            for (const QString &part : rel.split(QLatin1Char('/'))) {
              if (skip.contains(part)) { skipped = true; break; }
            }
            if (!skipped) rels.append(rel);
          }
          for (auto it = fileCache.begin(); it != fileCache.end();) {
            if (now - it.value().first >= 10000) it = fileCache.erase(it);
            else ++it;
          }
          if (fileCache.size() >= 16) fileCache.clear();
          fileCache.insert(root, {now, rels});
        }
        int found = 0;
        for (const QString &rel : fileCache.value(root).second) {
          if (found >= 8) break;
          if (!rel.toLower().contains(lower)) continue;
          items.append({QStringLiteral("file"), rel, QStringLiteral("Files"),
                        QStringLiteral("Open file"), QString(), QString(),
                        [this, rel] { openFile(rel); }});
          ++found;
        }
      }
    }
    return items;
  };

  auto *palette = new CommandPalette(std::move(commands), std::move(provider), centralWidget());
  Q_UNUSED(palette);
}

void MainWindow::showQuickOpen()
{
  if (workspace_.root().isEmpty() || !QFileInfo(workspace_.root()).isDir()) {
    toast(QStringLiteral("Open a project folder first"), false);
    return;
  }
  QuickOpenDialog dialog(workspace_.root(), this);
  if (dialog.exec() != QDialog::Accepted) return;
  const QString path = dialog.chosen();
  if (!path.isEmpty()) openFile(path);
}

void MainWindow::showMenu(const QString &name, const QPoint &position)
{
  // app.js menuItems: File / Edit / View / Help with the same entries,
  // rendered as the glass context menu (same theme/animation as the task
  // menu). A Window menu (Minimize / Zoom / Close) follows the HIG menu
  // order. Accelerators shown are display text only — every one of them
  // already has an independent QShortcut on this window.
  if (glassBarMenu_) glassBarMenu_->deleteLater();
  auto *menu = new ContextMenu(this);
  glassBarMenu_ = menu;
  connect(menu, &ContextMenu::openChanged, this, [this, menu](bool open) {
    if (!open) {
      menu->deleteLater();
      if (glassBarMenu_ == menu)
        titleBar_->setOpenMenu(QString());
    }
  });

  QVector<GlassMenuItem> items;
  const auto add = [&items, menu](const QString &text, const QString &iconName,
                                  const QString &shortcut, std::function<void()> action) {
    GlassMenuItem item;
    item.label = text;
    if (!iconName.isEmpty()) {
      item.icon = QIcon(iconPixmap(iconName, 16, theme().textSecondary, menu->devicePixelRatioF()));
    }
    if (!shortcut.isEmpty())
      item.shortcut = QKeySequence(shortcut).toString();
    item.onSelect = [action] { if (action) action(); };
    items.append(item);
  };
  const auto separator = [&items] { items.append(GlassMenuItem::separator()); };

  if (name == QStringLiteral("File")) {
    add(QStringLiteral("New task"), QStringLiteral("plus"), QStringLiteral("Ctrl+N"), [this] { newTask(); });
    add(QStringLiteral("Open project folder…"), QStringLiteral("folder"), QStringLiteral("Ctrl+O"),
        [this] { openProject(); });
    add(QStringLiteral("Open Code Editor"), QStringLiteral("code"), QStringLiteral("Ctrl+Shift+I"),
        [this] { showIde(); });
    add(QStringLiteral("Open LazyCoder Studio (3D Architecture)"), QStringLiteral("cube"), QString(),
        [this] { showPascal(); });
    separator();
    add(QStringLiteral("Settings…"), QStringLiteral("settings"), QStringLiteral("Ctrl+,"),
        [this] { showSettings(); });
    separator();
    add(QStringLiteral("Close window"), QString(), QString(), [this] { close(); });
  } else if (name == QStringLiteral("Edit")) {
    const auto edit = [](const char *slot) {
      if (QWidget *focus = QApplication::focusWidget()) QMetaObject::invokeMethod(focus, slot);
    };
    add(QStringLiteral("Undo"), QString(), QStringLiteral("Ctrl+Z"), [edit] { edit("undo"); });
    add(QStringLiteral("Redo"), QString(), QStringLiteral("Ctrl+Shift+Z"), [edit] { edit("redo"); });
    separator();
    add(QStringLiteral("Cut"), QString(), QStringLiteral("Ctrl+X"), [edit] { edit("cut"); });
    add(QStringLiteral("Copy"), QString(), QStringLiteral("Ctrl+C"), [edit] { edit("copy"); });
    add(QStringLiteral("Paste"), QString(), QStringLiteral("Ctrl+V"), [edit] { edit("paste"); });
    add(QStringLiteral("Select all"), QString(), QStringLiteral("Ctrl+A"), [edit] { edit("selectAll"); });
  } else if (name == QStringLiteral("View")) {
    add(QStringLiteral("Toggle sidebar"), QStringLiteral("sidebar"), QStringLiteral("Ctrl+B"),
        [this] { sidebar_->setCollapsed(!sidebar_->isCollapsed()); });
    add(QStringLiteral("Open Code Editor"), QStringLiteral("code"), QStringLiteral("Ctrl+Shift+I"),
        [this] { showIde(); });
    add(QStringLiteral("Open LazyCoder Studio (3D Architecture)"), QStringLiteral("cube"), QString(),
        [this] { showPascal(); });
    add(QStringLiteral("Toggle terminal"), QStringLiteral("terminal"), QStringLiteral("Ctrl+`"),
        [this] { toggleTerminal(); });
    add(QStringLiteral("Open changed files"), QStringLiteral("diff"), QStringLiteral("Ctrl+Shift+G"),
        [this] { showEnvironmentPanel(); });
    separator();
    add(QStringLiteral("Toggle dark theme"), QStringLiteral("moon"), QStringLiteral("Ctrl+Shift+T"),
        [this] { toggleDarkTheme(); });
    add(QStringLiteral("Notifications"), QStringLiteral("bell"), QString(),
        [this] {
          if (auto *strip = static_cast<StatusStrip *>(statusBar_)) {
            showNotifications(strip->mapToGlobal(QPoint(strip->width() - 20, -4)));
          }
        });
  } else if (name == QStringLiteral("Window")) {
    add(QStringLiteral("Minimize"), QStringLiteral("window-minimize"), QStringLiteral("Ctrl+M"),
        [this] { showMinimized(); });
    add(QStringLiteral("Zoom"), QStringLiteral("window-restore"), QString(),
        [this] { isMaximized() ? showNormal() : showMaximized(); });
    separator();
    add(QStringLiteral("Close window"), QString(), QString(), [this] { close(); });
  } else {
    add(QStringLiteral("About this build"), QStringLiteral("info"), QString(),
        [this] { showSettingsTab(QStringLiteral("about")); });
    add(QStringLiteral("Keyboard shortcuts"), QStringLiteral("command"), QString(),
        [this] { showShortcuts(); });
    separator();
    // HIG: a Help menu also points at documentation and a way to report issues.
    add(QStringLiteral("LazyCode website"), QStringLiteral("globe"), QString(), [] {
      QDesktopServices::openUrl(QUrl(QStringLiteral("https://lazycode.lazyconverter.space/")));
    });
    add(QStringLiteral("Report an issue"), QStringLiteral("circle-alert"), QString(), [] {
      QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/SanjaiM89/lazycoder/issues")));
    });
  }
  menu->setItems(items);
  menu->setMenuLabel(name);
  titleBar_->setOpenMenu(name);
  menu->openAt(position);
}

void MainWindow::showShortcuts()
{
  auto *dialog = new ShortcutsDialog(centralWidget());
  dialog->show();
  dialog->raise();
  dialog->setFocus();
}

void MainWindow::toast(const QString &message, bool error)
{
  notifyUser(error ? QStringLiteral("Error") : QString(), message,
             error ? QStringLiteral("error") : QStringLiteral("info"), {}, {}, 6000, false);
}

void MainWindow::updateNotificationBell()
{
  if (!statusBar_) return;
  const bool hasUnread = std::any_of(notifications_.begin(), notifications_.end(),
                                     [](const Notification &n) { return !n.read; });
  static_cast<StatusStrip *>(statusBar_)->setUnread(hasUnread);
}

void MainWindow::notify(const QString &title, const QString &detail, const QString &kind)
{
  notifyUser(title, detail, kind, {}, {}, 5200, true);
}

// Every app notification goes through here: history + bell dot, then the
// custom in-app NotificationCenter while the window is open, or the platform
// OS notification when LazyCode is hidden, minimized or closed.
void MainWindow::notifyUser(const QString &title, const QString &detail, const QString &kind,
                            const QString &actionText, const QString &actionId, int timeoutMs,
                            bool recordHistory)
{
  if (recordHistory) {
    notifications_.prepend(Notification{title, detail, kind, QDateTime::currentMSecsSinceEpoch(), false});
    while (notifications_.size() > 24) notifications_.removeLast();
    updateNotificationBell();
  }
  const bool windowOpen = isVisible() && !isMinimized();
  const QString osTitle = title.trimmed().isEmpty() ? QStringLiteral("LazyCode") : title;
  const QString osBody = detail.trimmed().isEmpty() ? title : detail;
  if (windowOpen && notificationCenter_) {
    notificationCenter_->notify(title, detail, kind, actionText, actionId, timeoutMs);
    if (settings_.notifications && !isActiveWindow()) notify::send(osTitle, osBody, kind);
  } else {
    notify::send(osTitle, osBody, kind);
  }
}

void MainWindow::handleNotificationAction(const QString &actionId)
{
  if (actionId == QStringLiteral("team:chat") || actionId == QStringLiteral("team:board")) {
    if (!teamPage_) return;
    if (pascalActive_) leavePascal();
    if (pages_ && pages_->currentWidget() != teamPage_) teamReturnPage_ = pages_->currentWidget();
    if (sidebar_) sidebar_->setTeamModeActive(true);
    if (pages_) pages_->setCurrentWidget(teamPage_);
    if (actionId == QStringLiteral("team:board")) teamPage_->showBoard();
    else teamPage_->showWorkspace();
    return;
  }
  if (actionId.startsWith(QStringLiteral("task:"))) {
    openSession(actionId.mid(5));
    return;
  }
  if (actionId.startsWith(QStringLiteral("settings:"))) {
    showSettingsTab(actionId.mid(9));
    return;
  }
}

void MainWindow::showNotifications(const QPoint &anchor)
{
  // Opening marks everything read (app.js openNotifications).
  for (Notification &n : notifications_) n.read = true;
  updateNotificationBell();

  const QRect anchorRect(anchor.x() - 24, anchor.y(), 24, 6);
  showAnchoredPopupRect(anchorRect, true, true, [this](QVBoxLayout *layout) {
    const Theme &t = theme();
    // .popover-head: title + count pill.
    auto *head = new QWidget;
    auto *headLayout = new QHBoxLayout(head);
    headLayout->setContentsMargins(8, 6, 8, 5);
    headLayout->addWidget(makeLabel(QStringLiteral("Notifications"), t.textPrimary,
                                    uiFont(12, QFont::DemiBold), head));
    headLayout->addStretch(1);
    auto *pill = new QFrame(head);
    pill->setFrameShape(QFrame::NoFrame);
    pill->setAutoFillBackground(!backdrop::active());
    {
      QPalette pillPalette = pill->palette();
      const QColor pillBg = backdrop::active() ? QColor(Qt::transparent) : t.bgMuted;
      pillPalette.setColor(QPalette::Window, pillBg);
      pillPalette.setColor(QPalette::Base, pillBg);
      pill->setPalette(pillPalette);
    }
    auto *pillLayout = new QHBoxLayout(pill);
    pillLayout->setContentsMargins(6, 1, 6, 1);
    pillLayout->addWidget(makeLabel(QString::number(notifications_.size()), t.textSecondary,
                                    uiFont(10, QFont::Medium), pill));
    headLayout->addWidget(pill);
    layout->addWidget(head);

    if (notifications_.isEmpty()) {
      auto *empty = makeLabel(QStringLiteral("Nothing yet. Completed tasks and errors "
                                             "will show up here."),
                              t.textTertiary, uiFont(11), layout->parentWidget());
      empty->setWordWrap(true);
      empty->setFixedWidth(272);
      empty->setContentsMargins(8, 14, 8, 14);
      layout->addWidget(empty);
      return;
    }

    for (const Notification &notification : notifications_) {
      auto *row = new QWidget;
      auto *rowLayout = new QHBoxLayout(row);
      rowLayout->setContentsMargins(8, 7, 8, 7);
      rowLayout->setSpacing(8);
      QColor dotColor = t.info;
      if (notification.kind == QStringLiteral("success")) dotColor = t.success;
      else if (notification.kind == QStringLiteral("error")) dotColor = t.danger;
      else if (notification.kind == QStringLiteral("warning")) dotColor = t.warning;
      auto *dot = new QLabel(row);
      {
        QPixmap pixmap(12, 12);
        pixmap.setDevicePixelRatio(row->devicePixelRatioF());
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(dotColor);
        painter.drawEllipse(QPointF(6, 6), 3, 3);
        dot->setPixmap(pixmap);
      }
      dot->setFixedSize(6, 6);
      rowLayout->addWidget(dot, 0, Qt::AlignTop);
      auto *copy = new QWidget(row);
      auto *copyLayout = new QVBoxLayout(copy);
      copyLayout->setContentsMargins(0, 0, 0, 0);
      copyLayout->setSpacing(1);
      copyLayout->addWidget(makeLabel(notification.title, t.textPrimary,
                                      uiFont(12, QFont::Medium), copy));
      if (!notification.detail.isEmpty()) {
        auto *detail = makeLabel(notification.detail, t.textSecondary, uiFont(11), copy);
        detail->setWordWrap(true);
        detail->setFixedWidth(262);
        copyLayout->addWidget(detail);
      }
      copyLayout->addWidget(makeLabel(relativeTime(notification.at), t.textMuted,
                                      uiFont(10), copy));
      rowLayout->addWidget(copy, 1);
      layout->addWidget(row);
    }

    if (!backdrop::active()) {
      auto *sep = new QFrame;
      sep->setFrameShape(QFrame::HLine);
      sep->setFixedHeight(1);
      sep->setAutoFillBackground(true);
      {
        QPalette sepPalette;
        sepPalette.setColor(QPalette::Window, t.borderTertiary);
        sepPalette.setColor(QPalette::Base, t.borderTertiary);
        sep->setPalette(sepPalette);
      }
      sep->setContentsMargins(8, 4, 8, 4);
      layout->addWidget(sep);
    }
    popupMenuItem(layout, QString(), QStringLiteral("Clear all"), [this] {
      notifications_.clear();
      updateNotificationBell();
    });
  });
}


namespace {

// background.js backgroundEntries: shells whose output says they moved to
// the background, plus shell tools still marked running.
QVector<MainWindow::BackgroundEntry> backgroundEntriesOf(const Session &session)
{
  static const QRegularExpression movedRe(
      QStringLiteral(R"(^[ \t]*(?:command\s+(?:was\s+)?moved to the background|command ran \d+\s+(?:s|sec|secs|second|seconds)\s+and\s+was\s+moved to the background)(?:\s*\(shell ID:\s*([^)]+)\))?)"),
      QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption);
  static const QRegularExpression pidRe(QStringLiteral(R"(^PID:\s*(\d+)\s*$)"),
                                        QRegularExpression::MultilineOption);
  QVector<MainWindow::BackgroundEntry> entries;
  QSet<QString> seen;
  for (const Message &message : session.messages) {
    for (const ToolCall &tool : message.toolCalls) {
      const QString command = tool.input.value(QStringLiteral("command")).toString().trimmed();
      if (command.isEmpty()) continue;
      const QRegularExpressionMatch moved = movedRe.match(tool.output);
      const bool running = tool.status == QStringLiteral("running");
      if (!moved.hasMatch() && !running) continue;
      const QString key = QStringLiteral("shell:")
          + (tool.id.isEmpty() ? QString::number(entries.size()) : tool.id);
      if (seen.contains(key)) continue;
      seen.insert(key);
      MainWindow::BackgroundEntry entry;
      entry.key = key;
      entry.kind = QStringLiteral("shell");
      entry.command = command;
      entry.shellId = moved.hasMatch() ? moved.captured(1).trimmed() : QString();
      entry.toolId = tool.id;
      entry.messageId = message.id;
      entry.pid = moved.hasMatch() ? pidRe.match(tool.output).captured(1).toInt() : 0;
      entry.status = moved.hasMatch() ? QStringLiteral("background") : QStringLiteral("running");
      entries.append(entry);
    }
  }
  return entries;
}

} // namespace

// app.js renderBackground: hidden while a turn runs; shell chips need a
// live process (pid reported, or /proc confirms the command is running).
void MainWindow::refreshBackgroundBar()
{
  refreshBackgroundBarFor(activeChatView());
}

void MainWindow::refreshAllBackgroundBars()
{
  if (registry_) {
    for (ChatView *view : registry_->views()) refreshBackgroundBarFor(view);
  }
}

void MainWindow::refreshBackgroundBarFor(ChatView *view)
{
  if (!view || !view->backgroundBar() || !view->backgroundLayout()) return;
  QWidget *bar = view->backgroundBar();
  QHBoxLayout *layout = view->backgroundLayout();
  const QString sessionId = view->sessionId();
  const bool busy = agent_ && !sessionId.isEmpty() && agent_->isRunning(sessionId);
  if (busy) {
    backgroundBusySessions_.insert(sessionId);
    // Clear existing chips while this session is actively working.
    while (layout->count() > 1) {
      QLayoutItem *item = layout->takeAt(0);
      if (QWidget *widget = item->widget()) widget->deleteLater();
      delete item;
    }
    bar->hide();
    return;
  }
  if (backgroundBusySessions_.remove(sessionId)) backgroundAlive_.clear();

  QVector<BackgroundEntry> entries;
  const Session *session = store_ ? store_->find(sessionId) : nullptr;
  if (session) entries = backgroundEntriesOf(*session);

  if (view == activeChatView()) {
    if (auto *panel = static_cast<TerminalPanel *>(terminal_)) {
      if (panel->hasSession()) {
        BackgroundEntry entry;
        entry.key = QStringLiteral("terminal:main");
        entry.kind = QStringLiteral("terminal");
        entry.command = panel->sessionCwd();
        entry.status = QStringLiteral("running");
        entries.append(entry);
      }
    }
  }
  if (agent_ && !sessionId.isEmpty()) {
    for (const BackgroundProcessInfo &info : agent_->backgroundProcesses(sessionId)) {
      if (!info.running) continue;
      BackgroundEntry entry;
      entry.key = QStringLiteral("process:") + info.id;
      entry.kind = QStringLiteral("process");
      entry.processId = info.id;
      entry.command = info.command;
      entry.status = QStringLiteral("running");
      if (session) {
        for (const Message &message : session->messages) {
          for (const ToolCall &tool : message.toolCalls) {
            if (tool.input.value(QStringLiteral("command")).toString().trimmed()
                == info.command.trimmed()) {
              entry.toolId = tool.id;
            }
          }
        }
      }
      entries.append(entry);
    }
  }

  // Prune dismissals for processes that no longer exist.
  {
    QSet<QString> liveKeys;
    for (const BackgroundEntry &entry : entries) liveKeys.insert(entry.key);
    for (auto it = dismissedBackground_.begin(); it != dismissedBackground_.end();) {
      if (!liveKeys.contains(*it)) it = dismissedBackground_.erase(it);
      else ++it;
    }
  }
  QVector<BackgroundEntry> visible;
  for (const BackgroundEntry &entry : entries) {
    if (dismissedBackground_.contains(entry.key)) continue;
    if (entry.kind != QStringLiteral("shell")) {
      visible.append(entry);
      continue;
    }
    const auto cached = backgroundAlive_.constFind(entry.key);
    if (entry.pid > 0) {
      if (cached == backgroundAlive_.constEnd() || cached.value().first) visible.append(entry);
    } else if (cached != backgroundAlive_.constEnd() && cached.value().first) {
      visible.append(entry);
    }
  }
  refreshBackgroundLiveness(entries, sessionId);
  // renderBackgroundBarFor(view, visible) inlined below via helper lambda logic
  // Remove old chips from this view's bar.
  while (layout->count() > 1) {
    QLayoutItem *item = layout->takeAt(0);
    if (QWidget *widget = item->widget()) widget->deleteLater();
    delete item;
  }
  for (const BackgroundEntry &entry : visible) {
    const bool liveKnown = backgroundAlive_.value(entry.key, {false, 0}).first;
    const bool killable = entry.kind == QStringLiteral("terminal")
        || entry.kind == QStringLiteral("process") || entry.pid > 0 || liveKnown;
    const QString label = entry.kind == QStringLiteral("terminal")
        ? QStringLiteral("Terminal")
        : entry.command;
    const QString kindText = entry.kind == QStringLiteral("terminal")
        ? QStringLiteral("running")
        : entry.status;
    const QString tip = entry.kind == QStringLiteral("terminal")
        ? QStringLiteral("Stop terminal")
        : QStringLiteral("Terminate this process");
    auto *chip = new BgChip(label, kindText, killable, tip, bar);
    chip->setToolTip(entry.command.isEmpty() ? label : entry.command);
    const QString key = entry.key;
    QPointer<ChatView> target(view);
    chip->onOpen = [this, key, target] {
      if (target) target->activate();
      openBackground(key);
    };
    chip->onAction = [this, key, entry, killable, target] {
      if (target) target->activate();
      if (entry.kind == QStringLiteral("process")) {
        if (agent_) agent_->stopBackgroundProcess(entry.processId);
        dismissedBackground_.insert(key);
        if (target) refreshBackgroundBarFor(target.data());
      } else if (entry.kind == QStringLiteral("terminal")) {
        stopBackgroundTerminal();
      } else if (killable) {
        stopBackgroundProcess(entry);
      } else {
        dismissedBackground_.insert(key);
        if (target) refreshBackgroundBarFor(target.data());
      }
    };
    layout->insertWidget(layout->count() - 1, chip);
  }
  const bool wasVisible = bar->isVisible();
  bar->setVisible(!visible.isEmpty());
  if (!visible.isEmpty() && !wasVisible) fadeIn(bar, 200);
}

void MainWindow::refreshBackgroundLiveness(const QVector<BackgroundEntry> &entries,
                                            const QString &sessionId)
{
  if (backgroundChecking_) return;
  struct Check {
    QString key;
    int pid = 0;
    QString command;
  };
  QVector<Check> stale;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  for (const BackgroundEntry &entry : entries) {
    if (entry.kind != QStringLiteral("shell")) continue;
    if (entry.pid <= 0 && entry.command.isEmpty()) continue;
    const auto cached = backgroundAlive_.constFind(entry.key);
    if (cached == backgroundAlive_.constEnd() || now - cached.value().second > 5000) {
      stale.append({entry.key, entry.pid, entry.command});
    }
  }
  if (stale.isEmpty()) return;
  const QString targetId = sessionId.isEmpty() ? activeSessionId_ : sessionId;
  const Session *session = store_->find(targetId);
  const QString root = (session && !session->workspace.isEmpty())
      ? session->workspace
      : workspace_.root();
  backgroundChecking_ = true;
  auto *watcher = new QFutureWatcher<QHash<QString, bool>>(this);
  connect(watcher, &QFutureWatcher<QHash<QString, bool>>::finished, this, [this, watcher] {
    backgroundChecking_ = false;
    const QHash<QString, bool> alive = watcher->result();
    const qint64 at = QDateTime::currentMSecsSinceEpoch();
    for (auto it = alive.constBegin(); it != alive.constEnd(); ++it) {
      backgroundAlive_[it.key()] = {it.value(), at};
    }
    watcher->deleteLater();
    refreshAllBackgroundBars();
  });
  watcher->setFuture(QtConcurrent::run([root, stale] {
    QHash<QString, bool> alive;
    for (const Check &check : stale) {
      alive[check.key] = !processtree::findBackgroundTargets(check.pid, check.command, root).isEmpty();
    }
    return alive;
  }));
}

void MainWindow::renderBackgroundBar(const QVector<BackgroundEntry> &visible)
{
  if (!backgroundBar_ || !backgroundLayout_) return;
  while (backgroundLayout_->count() > 1) {
    QLayoutItem *item = backgroundLayout_->takeAt(0);
    if (QWidget *widget = item->widget()) widget->deleteLater();
    delete item;
  }
  for (const BackgroundEntry &entry : visible) {
    const bool liveKnown = backgroundAlive_.value(entry.key, {false, 0}).first;
    const bool killable = entry.kind == QStringLiteral("terminal")
        || entry.kind == QStringLiteral("process") || entry.pid > 0 || liveKnown;
    const QString label = entry.kind == QStringLiteral("terminal")
        ? QStringLiteral("Terminal")
        : entry.command;
    const QString kindText = entry.kind == QStringLiteral("terminal")
        ? QStringLiteral("running")
        : entry.status;
    const QString tip = entry.kind == QStringLiteral("terminal")
        ? QStringLiteral("Stop terminal")
        : QStringLiteral("Terminate this process");
    auto *chip = new BgChip(label, kindText, killable, tip, backgroundBar_);
    chip->setToolTip(entry.command.isEmpty() ? label : entry.command);
    const QString key = entry.key;
    chip->onOpen = [this, key] { openBackground(key); };
    chip->onAction = [this, key, entry, killable] {
      if (entry.kind == QStringLiteral("process")) {
        if (agent_) agent_->stopBackgroundProcess(entry.processId);
        dismissedBackground_.insert(key);
        refreshBackgroundBar();
      } else if (entry.kind == QStringLiteral("terminal")) {
        stopBackgroundTerminal();
      } else if (killable) {
        stopBackgroundProcess(entry);
      } else {
        dismissedBackground_.insert(key);
        refreshBackgroundBar();
      }
    };
    backgroundLayout_->insertWidget(backgroundLayout_->count() - 1, chip);
  }
  const bool wasVisible = backgroundBar_->isVisible();
  backgroundBar_->setVisible(!visible.isEmpty());
  if (!visible.isEmpty() && !wasVisible) fadeIn(backgroundBar_, 200); // goal-in
}

void MainWindow::openBackground(const QString &key)
{
  if (key.startsWith(QStringLiteral("terminal:"))) {
    if (terminal_ && !terminal_->isVisible()) {
      toggleTerminal();
    } else if (terminal_) {
      terminal_->raise();
      static_cast<TerminalPanel *>(terminal_)->focusInput();
    }
    return;
  }
  for (const BackgroundEntry &entry : backgroundItems_) {
    if (entry.key == key) {
      if (thread_) thread_->scrollToToolCall(entry.toolId);
      return;
    }
  }
}

void MainWindow::stopBackgroundTerminal()
{
  if (auto *panel = static_cast<TerminalPanel *>(terminal_)) panel->stopProcess();
  QTimer::singleShot(900, this, [this] { refreshAllBackgroundBars(); });
}

void MainWindow::stopBackgroundProcess(const BackgroundEntry &entry)
{
  const Session *session = store_->find(activeSessionId_);
  const QString root = (session && !session->workspace.isEmpty())
      ? session->workspace
      : workspace_.root();
  const QString key = entry.key;
  auto *watcher = new QFutureWatcher<QVector<int>>(this);
  connect(watcher, &QFutureWatcher<QVector<int>>::finished, this, [this, watcher, key] {
    const QVector<int> stopped = watcher->result();
    watcher->deleteLater();
    if (!stopped.isEmpty()) {
      notifyUser(QStringLiteral("Background process"),
                 QStringLiteral("Terminated %1 process%2")
                     .arg(stopped.size())
                     .arg(stopped.size() == 1 ? QString() : QStringLiteral("es")),
                 QStringLiteral("success"), {}, {}, 2400, false);
    } else {
      notifyUser(QString(), QStringLiteral("That process already exited"), QStringLiteral("info"),
                 {}, {}, 2400, false);
    }
    dismissedBackground_.insert(key);
    refreshAllBackgroundBars();
  });
  watcher->setFuture(QtConcurrent::run([root, entry] {
    return processtree::stopBackgroundCommand(entry.pid, entry.command, root);
  }));
}

// ------------------------------------------------------------------- window
void MainWindow::restoreWindowState()
{
  QFile file(paths::windowStateFile());
  if (!file.open(QIODevice::ReadOnly)) return;
  const QJsonObject state = QJsonDocument::fromJson(file.readAll()).object();
  const int width = qBound(0, state.value(QStringLiteral("width")).toInt(0), 4000);
  const int height = qBound(0, state.value(QStringLiteral("height")).toInt(0), 3000);
  if (width > 600 && height > 400) resize(width, height);
  if (state.contains(QStringLiteral("x"))) {
    const int x = state.value(QStringLiteral("x")).toInt();
    const int y = state.value(QStringLiteral("y")).toInt();
    // Only restore the position when it lands on a connected screen:
    // a stale state from a disconnected monitor stranded the window
    // off-screen with no recovery path.
    const QRect wanted(x, y, qMax(width, 1), qMax(height, 1));
    bool onScreen = false;
    for (const QScreen *screen : QGuiApplication::screens()) {
      if (screen->availableGeometry().intersects(wanted)) {
        onScreen = true;
        break;
      }
    }
    if (onScreen) move(x, y);
  }
  if (state.value(QStringLiteral("maximized")).toBool()) showMaximized();
}

void MainWindow::saveWindowState()
{
  QJsonObject state;
  state[QStringLiteral("x")] = pos().x();
  state[QStringLiteral("y")] = pos().y();
  state[QStringLiteral("width")] = width();
  state[QStringLiteral("height")] = height();
  state[QStringLiteral("maximized")] = isMaximized();
  writeJsonFile(paths::windowStateFile(), state);
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
  QMainWindow::resizeEvent(event);
  if (notificationCenter_ && centralWidget()) {
    notificationCenter_->reposition();
    notificationCenter_->raise();
  }
  if (boot_ && centralWidget()) {
    boot_->setGeometry(centralWidget()->rect());
    boot_->raise();
  }
  if (themeLoader_ && centralWidget() && themeLoader_->isVisible()) {
    themeLoader_->setGeometry(centralWidget()->rect());
    themeLoader_->raise();
  }
  if (activitySidebar_) activitySidebar_->repositionOverlays();
  applyPanelWidths();
  applyConversationWidths();
  if (terminal_ && terminal_->isVisible() && centralWidget()) {
    const QRect area = centralWidget()->rect();
    terminal_->setGeometry(48, qMax(0, area.height() - 24 - 276), qMax(200, area.width() - 48 - 24), 276);
  }
}

void MainWindow::setupSystemTray()
{
  if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
  tray_ = new QSystemTrayIcon(appIcon(), this);
  tray_->setToolTip(QStringLiteral("LazyCode"));
  auto *menu = new QMenu(this);
  menu->addAction(QStringLiteral("Show LazyCode"), this, [this] {
    showNormal();
    raise();
    activateWindow();
  });
  menu->addSeparator();
  menu->addAction(QStringLiteral("Quit LazyCode"), this, [this] {
    quitting_ = true;
    showNormal();
    raise();
    activateWindow();
    close();
  });
  tray_->setContextMenu(menu);
  connect(tray_, &QSystemTrayIcon::activated, this,
          [this](QSystemTrayIcon::ActivationReason reason) {
            if (reason == QSystemTrayIcon::DoubleClick
                || reason == QSystemTrayIcon::Trigger) {
              showNormal();
              raise();
              activateWindow();
            }
          });
  tray_->show();
  // The window may now hide to the tray instead of quitting the app;
  // closeEvent decides between background, stay, and quit.
  qApp->setQuitOnLastWindowClosed(false);
}

bool MainWindow::anySessionRunning() const
{
  if (!agent_ || !store_) return false;
  for (const Session &session : store_->sessions()) {
    if (agent_->isRunning(session.id)) return true;
  }
  return false;
}

// Same glass treatment as the delete confirmation (confirmGlassAction),
// with a third choice: keep working in the background tray.
int MainWindow::confirmCloseWhileRunning()
{
  auto *dialog = new GlassDialog(centralWidget());
  dialog->setTitle(QStringLiteral("Task still running"));
  dialog->setDescription(QStringLiteral(
      "A task is still running. Keep LazyCode running in the background "
      "(system tray) so it can finish, or quit the app now?"));
  auto *cancel = new GlassButton(QStringLiteral("Cancel"), dialog);
  auto *quit = new GlassButton(QStringLiteral("Quit app"), dialog);
  quit->setDestructive(true);
  auto *background = new GlassButton(QStringLiteral("Run in background"), dialog);
  dialog->setActions({cancel, quit, background});
  dialog->setControlled(true);
  connect(dialog, &GlassDialog::openChangeRequested, dialog, &GlassDialog::setOpen);

  int choice = 0; // Cancel / Escape / outside click: stay
  connect(cancel, &QAbstractButton::clicked, dialog, [dialog] { dialog->setOpen(false); });
  connect(quit, &QAbstractButton::clicked, dialog, [dialog, &choice] {
    choice = 2;
    dialog->setOpen(false);
  });
  connect(background, &QAbstractButton::clicked, dialog, [dialog, &choice] {
    choice = 1;
    dialog->setOpen(false);
  });

  QEventLoop loop;
  connect(dialog, &GlassDialog::openChanged, &loop, [&loop](bool open) {
    if (!open) QTimer::singleShot(170, &loop, &QEventLoop::quit);
  });
  connect(dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
  dialog->setOpen(true);
  loop.exec();
  dialog->deleteLater();
  return choice;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
  if (idePage_) idePage_->collectWorkbenchState();
  saveWindowState();
  saveSettings();
  if (windows_) windows_->saveState();
  // Closing the main window while pop-out chat windows are open must not
  // terminate the app (or cancel turns running in those windows).
  if (!quitting_ && windows_ && windows_->hasPopouts()) {
    QMainWindow::closeEvent(event);
    event->accept();
    return;
  }
  if (quitting_) {
    closeConfirmed_ = true;
    QMainWindow::closeEvent(event);
    QApplication::quit();
    event->accept();
    return;
  }
  if (!closeConfirmed_ && tray_ && !quitting_) {
    if (anySessionRunning()) {
      const int choice = confirmCloseWhileRunning();
      if (choice == 1) {
        // Keep running in the tray; the agent loop is unaffected by the
        // hidden window and desktop notifications report completion.
        hide();
        event->ignore();
        return;
      }
      if (choice == 0) {
        event->ignore();
        return;
      }
      // choice == 2: quit outright below.
    }
    // No task running (or the user chose Quit): close the whole app.
    closeConfirmed_ = true;
    QMainWindow::closeEvent(event);
    QApplication::quit();
    event->accept();
    return;
  }
  QMainWindow::closeEvent(event);
}


// ------------------------------------------------------------ background service
void MainWindow::initService()
{
  serviceClient_ = new service::ServiceClient(this);
  connect(serviceClient_, &service::ServiceClient::connectedChanged, this, [this](bool connected) {
    if (connected) {
      serviceConnectTries_ = 0;
      updateServiceState(QStringLiteral("running"));
      refreshInbox(inboxFilter_, inboxPanel_ && inboxPanel_->isVisible());
      loadAutomations();
    } else {
      updateServiceState(serviceConnectTries_ > 6 ? QStringLiteral("error")
                                                  : QStringLiteral("stopped"));
    }
  });
  connect(serviceClient_, &service::ServiceClient::eventReceived, this, &MainWindow::onServiceEvent);
  if (titleBar_) {
    connect(titleBar_, &TitleBar::serviceRequested, this, &MainWindow::showServiceMenu);
    connect(titleBar_, &TitleBar::inboxRequested, this, [this] { openInbox(); });
  }
  serviceClient_->connectAsync();
  serviceTimer_ = new QTimer(this);
  serviceTimer_->setInterval(1500);
  connect(serviceTimer_, &QTimer::timeout, this, [this] {
    if (!serviceClient_ || serviceClient_->isConnected()) return;
    if (!serviceSpawnTried_) {
      serviceSpawnTried_ = true;
      startDetachedService();
    }
    ++serviceConnectTries_;
    serviceClient_->connectAsync();
    if (serviceConnectTries_ == 7) updateServiceState(QStringLiteral("error"));
  });
  // Tests construct MainWindow in-process with the QtTest app name; never
  // leave background lazycoderd daemons behind for every test binary.
  if (QCoreApplication::applicationName() == QStringLiteral("LazyCoder")) serviceTimer_->start();
  updateServiceState(serviceClient_->isConnected() ? QStringLiteral("running")
                                                   : QStringLiteral("stopped"));
  if (serviceClient_->isConnected()) refreshInbox(inboxFilter_, false);
}

void MainWindow::updateServiceState(const QString &state)
{
  if (titleBar_) titleBar_->setServiceState(state);
}

void MainWindow::showServiceMenu(const QPoint &globalPosition)
{
  auto *menu = new QMenu(this);
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->addAction(QStringLiteral("Start service"), this, [this] {
    serviceSpawnTried_ = true;
    serviceConnectTries_ = 0;
    startDetachedService();
    QTimer::singleShot(500, this, [this] {
      if (!serviceClient_) return;
      serviceClient_->connectAsync();
      if (serviceClient_->isConnected()) updateServiceState(QStringLiteral("running"));
    });
  });
  menu->addAction(QStringLiteral("Stop all tasks"), this, [this] {
    if (!serviceClient_ || !serviceClient_->isConnected()) return;
    serviceClient_->request(QStringLiteral("stop_all"), {}, [this](bool, const QJsonObject &) {
      toast(QStringLiteral("Stopped all background tasks"));
      refreshInbox(inboxFilter_, inboxPanel_ && inboxPanel_->isVisible());
    });
  });
  menu->addAction(QStringLiteral("Stop service"), this, [this] {
    if (serviceClient_ && serviceClient_->isConnected())
      serviceClient_->request(QStringLiteral("shutdown"), {}, nullptr);
  });
  menu->addSeparator();
  menu->addAction(QStringLiteral("Open log"), this, [this] {
    QDesktopServices::openUrl(QUrl::fromLocalFile(paths::logsDir()));
  });
  menu->popup(globalPosition);
}

void MainWindow::refreshInbox(const QString &filter, bool show)
{
  if (filter == QStringLiteral("inbox") || filter == QStringLiteral("waiting") ||
      filter == QStringLiteral("finished"))
    inboxFilter_ = filter;
  if (!serviceClient_ || !serviceClient_->isConnected()) {
    if (titleBar_) titleBar_->setInboxCount(0);
    if (sidebar_) sidebar_->setInboxCount(0);
    if (show && inboxPanel_) {
      static_cast<InboxPanel *>(inboxPanel_)->setTasks(
          QJsonArray(), inboxFilter_ == QStringLiteral("inbox") ? QStringLiteral("inbox") : inboxFilter_);
      static_cast<InboxPanel *>(inboxPanel_)->setMessage(
          QStringLiteral("The background service is offline — start it from the Service pill in the title bar."));
    }
    return;
  }
  const QJsonObject args = inboxFilter_ == QStringLiteral("inbox")
      ? QJsonObject()
      : QJsonObject{{QStringLiteral("filter"), inboxFilter_}};
  serviceClient_->request(inboxFilter_ == QStringLiteral("inbox") ? QStringLiteral("inbox")
                                                                  : QStringLiteral("list_tasks"),
                          args, [this, show](bool ok, const QJsonObject &reply) {
    if (!ok || !reply.value(QStringLiteral("ok")).toBool()) return;
    const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
    inboxCount_ = result.value(QStringLiteral("count")).toInt(inboxCount_);
    if (titleBar_) titleBar_->setInboxCount(inboxCount_);
    if (sidebar_) sidebar_->setInboxCount(inboxCount_);
    if (show && inboxPanel_) {
      auto *panel = static_cast<InboxPanel *>(inboxPanel_);
      panel->setTasks(result.value(QStringLiteral("tasks")).toArray(), inboxFilter_);
      panel->setMessage(QString());
    }
  });
}

void MainWindow::openInbox(const QString &filter)
{
  inboxFilter_ = filter;
  QWidget *host = centralWidget();
  if (!inboxPanel_) {
    auto *panel = new InboxPanel(host);
    inboxPanel_ = panel;
    panel->onFilter = [this](const QString &f) { refreshInbox(f, true); };
    panel->onOpenTask = [this](const QJsonObject &task) { openServiceTask(task); };
    panel->onStopAll = [this] {
      if (!serviceClient_ || !serviceClient_->isConnected()) return;
      serviceClient_->request(QStringLiteral("stop_all"), {}, [this](bool, const QJsonObject &) {
        refreshInbox(inboxFilter_, true);
      });
    };
    panel->onClose = [this] { if (inboxPanel_) inboxPanel_->hide(); };
  }
  if (inboxPanel_) {
    inboxPanel_->setGeometry(host->rect());
    inboxPanel_->show();
    inboxPanel_->raise();
    inboxPanel_->setFocus();
  }
  refreshInbox(filter, true);
}

void MainWindow::openServiceTask(const QJsonObject &task)
{
  const QString id = task.value(QStringLiteral("id")).toString();
  const QString sessionId = task.value(QStringLiteral("session_id")).toString();
  if (serviceClient_ && serviceClient_->isConnected())
    serviceClient_->request(QStringLiteral("mark_read"), QJsonObject{{QStringLiteral("id"), id}}, nullptr);
  if (inboxPanel_) inboxPanel_->hide();
  if (sessionId.isEmpty()) {
    toast(QStringLiteral("This task has no conversation yet"));
    return;
  }
  if (!store_->find(sessionId)) {
    store_->load();
    refreshSidebar();
  }
  if (store_->find(sessionId)) openSession(sessionId);
  else toast(QStringLiteral("The task conversation is not available yet"));
}

void MainWindow::onServiceEvent(const QString &name, const QJsonObject &payload)
{
  if (name == QStringLiteral("approval")) {
    const QJsonObject approval = payload.value(QStringLiteral("approval")).toObject();
    const QString id = approval.value(QStringLiteral("id")).toString();
    const QString sessionId = approval.value(QStringLiteral("session_id")).toString();
    if (id.isEmpty() || sessionId.isEmpty()) return;
    bool present = false;
    for (const PendingApprovalUi &entry : approvalQueue_.value(sessionId))
      if (entry.toolCallId == id) present = true;
    if (!present) {
      approvalQueue_[sessionId].append(PendingApprovalUi{
          id, approval.value(QStringLiteral("kind")).toString(),
          approval.value(QStringLiteral("description")).toString(), true});
    }
    updatePanelsForSession(sessionId);
    ChatView *owner = owningChatView(sessionId);
    if (owner && owner != activeChatView()) setSessionAttention(sessionId, true);
    refreshSidebar();
    toast(QStringLiteral("Approval needed: %1")
              .arg(approval.value(QStringLiteral("description")).toString()));
    if (inboxPanel_ && inboxPanel_->isVisible()) refreshInbox(inboxFilter_, true);
    return;
  }
  if (name == QStringLiteral("approval_resolved")) {
    const QJsonObject approval = payload.value(QStringLiteral("approval")).toObject();
    const QString id = approval.value(QStringLiteral("id")).toString();
    const QString sessionId = approval.value(QStringLiteral("session_id")).toString();
    for (auto it = approvalQueue_.begin(); it != approvalQueue_.end(); ++it) {
      auto &queue = it.value();
      for (int i = 0; i < queue.size(); ++i)
        if (queue[i].toolCallId == id) queue.removeAt(i--);
    }
    if (!sessionId.isEmpty()) updatePanelsForSession(sessionId);
    refreshSidebar();
    if (inboxPanel_ && inboxPanel_->isVisible()) refreshInbox(inboxFilter_, true);
    return;
  }
  if (name == QStringLiteral("task")) {
    const QJsonObject task = payload.value(QStringLiteral("task")).toObject();
    const QString id = task.value(QStringLiteral("id")).toString();
    const QString status = task.value(QStringLiteral("status")).toString();
    const bool terminal = status == QStringLiteral("done") || status == QStringLiteral("failed") ||
                          status == QStringLiteral("cancelled") || status == QStringLiteral("paused");
    if (terminal && task.value(QStringLiteral("unread")).toInt() == 1 &&
        !serviceNotifiedTasks_.contains(id)) {
      serviceNotifiedTasks_.insert(id);
      const QString title = task.value(QStringLiteral("title")).toString();
      const QString word = status == QStringLiteral("done")
          ? (task.value(QStringLiteral("verified")).toInt() == 1 ? QStringLiteral("finished — tests passed")
                                                                 : QStringLiteral("finished, not verified"))
          : status;
      toast(QStringLiteral("%1: %2").arg(title, word), status == QStringLiteral("failed"));
    }
    refreshInbox(inboxFilter_, inboxPanel_ && inboxPanel_->isVisible());
    return;
  }
  if (name == QStringLiteral("inbox")) {
    inboxCount_ = payload.value(QStringLiteral("count")).toInt(inboxCount_);
    if (titleBar_) titleBar_->setInboxCount(inboxCount_);
    if (sidebar_) sidebar_->setInboxCount(inboxCount_);
    if (inboxPanel_ && inboxPanel_->isVisible()) refreshInbox(inboxFilter_, true);
    return;
  }
  if (name == QStringLiteral("schedule") && usingServiceSchedules_) {
    loadAutomations();
  }
}

void MainWindow::answerApprovalDecision(const QString &toolCallId, int decision)
{
  bool serviceEntry = false;
  for (auto it = approvalQueue_.constBegin(); it != approvalQueue_.constEnd(); ++it) {
    for (const PendingApprovalUi &entry : it.value()) {
      if (entry.toolCallId == toolCallId && entry.service) serviceEntry = true;
    }
  }
  if (serviceEntry) {
    if (serviceClient_ && serviceClient_->isConnected()) {
      serviceClient_->request(QStringLiteral("answer_approval"),
                              QJsonObject{{QStringLiteral("id"), toolCallId},
                                          {QStringLiteral("decision"),
                                           decision == 0 ? QStringLiteral("deny")
                                                         : QStringLiteral("approve")},
                                          {QStringLiteral("by"), QStringLiteral("desktop")}},
                              nullptr);
    }
    return;
  }
  if (agent_)
    agent_->answerApproval(toolCallId, static_cast<AgentLoop::ApprovalDecision>(decision));
}

} // namespace lazycoder

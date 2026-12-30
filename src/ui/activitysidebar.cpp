#include "ui/activitysidebar.h"

#include "core/theme.h"
#include "ui/backdrop.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

namespace lazycoder {

namespace {

// Transient expanding concentric water-ripple overlay painted on orbHost_
// when the floating right sidebar collapses into the orb (or on event splash).
class WaterSplashOverlay : public QWidget {
public:
  QPointF center;
  QColor color;
  qreal t = 0.0;
  QTimer *timer = nullptr;
  qint64 startMs = 0;

  explicit WaterSplashOverlay(QWidget *parent, const QPointF &localCenter, const QColor &c)
      : QWidget(parent), center(localCenter), color(c)
  {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setGeometry(parent->rect());
    startMs = QDateTime::currentMSecsSinceEpoch();
    timer = new QTimer(this);
    timer->setInterval(16);
    connect(timer, &QTimer::timeout, this, [this] {
      const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - startMs;
      t = qBound<qreal>(0.0, elapsed / 620.0, 1.0);
      update();
      if (t >= 1.0) {
        timer->stop();
        hide();
        deleteLater();
      }
    });
    show();
    raise();
    timer->start();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    // 3 staggered concentric water rings + droplet burst.
    for (int i = 0; i < 3; ++i) {
      const qreal delay = i * 0.16;
      const qreal lt = qBound<qreal>(0.0, (t - delay) / (1.0 - delay), 1.0);
      if (lt <= 0.0 || lt >= 1.0) continue;
      const qreal eased = 1.0 - std::pow(1.0 - lt, 3.0);
      const qreal radius = 14.0 + eased * (92.0 - i * 16.0);
      const qreal alpha = (1.0 - lt) * (0.55 - i * 0.12);
      QColor ring = color;
      ring.setAlphaF(qBound<qreal>(0.0, alpha, 1.0));
      p.setPen(QPen(ring, 2.2 - i * 0.45));
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(center, radius, radius);
    }
    // 8 small splash droplets flying outward like a pebble hitting water.
    if (t < 0.78) {
      const qreal dt = t / 0.78;
      const qreal eased = 1.0 - std::pow(1.0 - dt, 2.4);
      const qreal alpha = (1.0 - dt) * 0.85;
      QColor drop = color;
      drop.setAlphaF(qBound<qreal>(0.0, alpha, 1.0));
      p.setPen(Qt::NoPen);
      p.setBrush(drop);
      for (int i = 0; i < 8; ++i) {
        const qreal ang = i * (3.14159265 * 2.0 / 8.0) + 0.25;
        const qreal dist = 16.0 + eased * 54.0;
        const qreal arc = std::sin(dt * 3.14159265) * 14.0;
        const qreal r = 3.2 * (1.0 - dt * 0.55);
        const QPointF pt(center.x() + std::cos(ang) * dist,
                         center.y() + std::sin(ang) * dist - arc);
        p.drawEllipse(pt, r, r);
      }
    }
  }
};

class SectionHeaderRow : public QWidget {
public:
  SectionHeaderRow(const QString &title, QLabel **countOut, QWidget *parent = nullptr)
      : QWidget(parent)
  {
    setFixedHeight(26);
    auto *lay = new QHBoxLayout(this);
    lay->setContentsMargins(6, 0, 6, 0);
    lay->setSpacing(6);
    auto *lbl = new QLabel(title, this);
    lbl->setFont(uiFont(11, QFont::DemiBold));
    const auto sync = [lbl] {
      QPalette pal;
      pal.setColor(QPalette::WindowText,
                   backdrop::active() ? QColor(255, 255, 255, 165) : theme().textMuted);
      lbl->setPalette(pal);
    };
    sync();
    QObject::connect(&ThemeManager::instance(), &ThemeManager::changed, lbl, sync);
    lay->addWidget(lbl);
    lay->addStretch(1);
    auto *cnt = new QLabel(this);
    cnt->setFont(uiFont(10.5, QFont::Medium));
    const auto syncCnt = [cnt] {
      QPalette pal;
      pal.setColor(QPalette::WindowText,
                   backdrop::active() ? QColor(255, 255, 255, 150) : theme().textTertiary);
      cnt->setPalette(pal);
    };
    syncCnt();
    QObject::connect(&ThemeManager::instance(), &ThemeManager::changed, cnt, syncCnt);
    lay->addWidget(cnt);
    if (countOut) *countOut = cnt;
  }
};

class ClickableRow : public QWidget {
public:
  std::function<void()> onClick;
  bool hovered = false;

  explicit ClickableRow(QWidget *parent = nullptr) : QWidget(parent)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool light = !backdrop::active() && !t.dark;
    p.setPen(Qt::NoPen);
    if (hovered) {
      p.setBrush(light ? QColor(0, 0, 0, 12) : QColor(255, 255, 255, 18));
    } else {
      p.setBrush(light ? QColor(0, 0, 0, 5) : QColor(255, 255, 255, 7));
    }
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10.0, 10.0);
  }
  void enterEvent(QEnterEvent *) override { hovered = true; update(); }
  void leaveEvent(QEvent *) override { hovered = false; update(); }
  void mouseReleaseEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && rect().contains(event->pos()) && onClick)
      onClick();
    QWidget::mouseReleaseEvent(event);
  }
};

class StatusGlyph : public QWidget {
public:
  QString status;
  explicit StatusGlyph(const QString &s, QWidget *parent = nullptr)
      : QWidget(parent), status(s)
  {
    setFixedSize(16, 16);
    setAttribute(Qt::WA_TransparentForMouseEvents);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool glass = backdrop::active();
    const QPointF c(width() / 2.0, height() / 2.0);
    if (status == QStringLiteral("completed")) {
      const QColor ok = glass ? QColor(116, 224, 152) : t.success;
      p.setPen(Qt::NoPen);
      p.setBrush(QColor(ok.red(), ok.green(), ok.blue(), 40));
      p.drawEllipse(c, 6.5, 6.5);
      paintIcon(p, QStringLiteral("check"), QRectF(3, 3, 10, 10), ok, 2.0);
    } else if (status == QStringLiteral("running") || status == QStringLiteral("in_progress")) {
      const QColor ccol = glass ? backdrop::accent() : t.info;
      p.setPen(Qt::NoPen);
      p.setBrush(QColor(ccol.red(), ccol.green(), ccol.blue(), 55));
      p.drawEllipse(c, 6.0, 6.0);
      p.setBrush(ccol);
      p.drawEllipse(c, 3.0, 3.0);
    } else if (status == QStringLiteral("failed") || status == QStringLiteral("error")) {
      const QColor bad = t.danger;
      p.setPen(Qt::NoPen);
      p.setBrush(QColor(bad.red(), bad.green(), bad.blue(), 48));
      p.drawEllipse(c, 6.0, 6.0);
      p.setBrush(bad);
      p.drawEllipse(c, 2.8, 2.8);
    } else {
      const QColor idle = glass ? QColor(255, 255, 255, 110) : t.borderStrong;
      p.setPen(QPen(idle, 1.3));
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(c, 4.8, 4.8);
    }
  }
};

} // namespace

// --------------------------------------------------------- ActivitySplashOrb
ActivitySplashOrb::ActivitySplashOrb(QWidget *parent) : QWidget(parent)
{
  // Extra canvas padding around the 44x44 orb so the jump + water ripples
  // never clip against the widget bounds.
  setFixedSize(116, 116);
  setCursor(Qt::PointingHandCursor);
  setAttribute(Qt::WA_Hover);
  setAttribute(Qt::WA_NoSystemBackground);
  setToolTip(QStringLiteral("Show Activity (tasks, agents, terminals)"));

  animTimer_ = new QTimer(this);
  animTimer_->setInterval(16);
  connect(animTimer_, &QTimer::timeout, this, [this] {
    const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - splashStartMs_;
    const qreal dur = 760.0;
    rippleT_ = qBound<qreal>(0.0, elapsed / dur, 1.0);
    if (jumpActive_) {
      // Elastic pebble bounce: leaps up ~14px then settles back into water.
      if (rippleT_ < 0.65) {
        const qreal jt = rippleT_ / 0.65;
        jumpY_ = -std::abs(std::sin(jt * 3.14159265 * 2.0)) * (1.0 - jt * 0.65) * 14.0;
      } else {
        jumpY_ = 0.0;
      }
    } else {
      jumpY_ = 0.0;
    }
    update();
    if (rippleT_ >= 1.0) {
      jumpActive_ = false;
      jumpY_ = 0.0;
      animTimer_->stop();
    }
  });
}

void ActivitySplashOrb::setBadgeCount(int count)
{
  badgeCount_ = qMax(0, count);
  update();
}

void ActivitySplashOrb::setSplashLabel(const QString &text)
{
  splashLabel_ = text;
  if (!text.isEmpty()) setToolTip(text);
}

void ActivitySplashOrb::triggerSplash(bool jump)
{
  splashStartMs_ = QDateTime::currentMSecsSinceEpoch();
  rippleT_ = 0.0;
  jumpActive_ = jump;
  if (isVisible()) {
    raise();
    if (!animTimer_->isActive()) animTimer_->start();
  }
  update();
}

void ActivitySplashOrb::repositionInParent()
{
  if (!parentWidget()) return;
  const QSize ps = parentWidget()->size();
  move(ps.width() - width() - 2, ps.height() - height() - 10);
  if (isVisible()) raise();
}

void ActivitySplashOrb::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const bool glass = backdrop::active();
  const QColor accent = glass ? backdrop::accent() : (t.dark ? QColor(235, 235, 240) : t.primary);

  const QPointF baseCenter(width() - 32.0, height() - 32.0);
  const QPointF orbCenter(baseCenter.x(), baseCenter.y() + jumpY_);

  // Expanding concentric water-splash rings from the base pool.
  if (rippleT_ < 1.0) {
    for (int i = 0; i < 3; ++i) {
      const qreal delay = i * 0.14;
      const qreal lt = qBound<qreal>(0.0, (rippleT_ - delay) / (1.0 - delay), 1.0);
      if (lt <= 0.0 || lt >= 1.0) continue;
      const qreal eased = 1.0 - std::pow(1.0 - lt, 3.0);
      const qreal radius = 22.0 + eased * (36.0 - i * 5.0);
      QColor ring = accent;
      ring.setAlphaF(qBound<qreal>(0.0, (1.0 - lt) * (0.65 - i * 0.15), 1.0));
      p.setPen(QPen(ring, 2.0 - i * 0.4));
      p.setBrush(Qt::NoBrush);
      p.drawEllipse(baseCenter, radius, radius);
    }
  }

  // Main floating circular orb (44 x 44).
  const QRectF orbRect(orbCenter.x() - 22.0, orbCenter.y() - 22.0, 44.0, 44.0);
  if (glass) {
    backdrop::paintGlass(this, p, orbRect, 22.0, hovered_ ? 140 : 110);
  } else {
    p.setPen(QPen(t.dark ? QColor(255, 255, 255, 34) : QColor(0, 0, 0, 26), 1.0));
    p.setBrush(t.dark ? QColor(34, 34, 36, hovered_ ? 245 : 225)
                      : QColor(252, 252, 254, hovered_ ? 248 : 234));
    p.drawEllipse(orbRect);
  }

  const QColor iconFg = glass ? QColor(255, 255, 255, 235) : t.textPrimary;
  paintIcon(p, QStringLiteral("layers"),
            QRectF(orbCenter.x() - 9.0, orbCenter.y() - 9.0, 18.0, 18.0), iconFg, 1.7);

  if (badgeCount_ > 0) {
    const QString text = QString::number(qMin(badgeCount_, 99));
    const QRectF badge(orbRect.right() - 15.0, orbRect.top() - 2.0, 18.0, 18.0);
    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawEllipse(badge);
    p.setFont(uiFont(9.5, QFont::Bold));
    p.setPen(glass || !t.dark ? QColor(20, 16, 20) : QColor(18, 18, 18));
    p.drawText(badge, Qt::AlignCenter, text);
  }
}

void ActivitySplashOrb::mousePressEvent(QMouseEvent *event)
{
  const QPointF baseCenter(width() - 32.0, height() - 32.0 + jumpY_);
  if (event->button() == Qt::LeftButton
      && QLineF(event->position(), baseCenter).length() <= 26.0) {
    emit clicked();
    event->accept();
    return;
  }
  event->ignore();
}

void ActivitySplashOrb::enterEvent(QEnterEvent *) { hovered_ = true; update(); }
void ActivitySplashOrb::leaveEvent(QEvent *) { hovered_ = false; update(); }

// ----------------------------------------------------------- ActivitySidebar
ActivitySidebar::ActivitySidebar(QWidget *parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("activitySidebar"));
  setFixedWidth(targetWidth_);
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
  setAttribute(Qt::WA_StyledBackground, false);
  repaintOnThemeChange(this);

  auto *outer = new QVBoxLayout(this);
  // Inset inside the floating rounded card (16px radius).
  outer->setContentsMargins(14, 12, 16, 14);
  outer->setSpacing(10);

  // Header row: branch icon + label + top-right circular minimize button.
  auto *head = new QWidget(this);
  auto *headLay = new QHBoxLayout(head);
  headLay->setContentsMargins(4, 0, 0, 0);
  headLay->setSpacing(7);

  auto *branchIcon = new QLabel(head);
  branchIcon->setFixedSize(16, 16);
  const auto syncBranchIcon = [branchIcon] {
    branchIcon->setPixmap(
        iconPixmap(QStringLiteral("git-branch"), 14,
                   backdrop::active() ? QColor(255, 255, 255, 210) : theme().textSecondary));
  };
  syncBranchIcon();
  connect(&ThemeManager::instance(), &ThemeManager::changed, branchIcon, syncBranchIcon);
  headLay->addWidget(branchIcon);

  branchLabel_ = new QLabel(QStringLiteral("Activity"), head);
  branchLabel_->setFont(uiFont(12.5, QFont::DemiBold));
  const auto syncBranchText = [this] {
    QPalette pal;
    pal.setColor(QPalette::WindowText,
                 backdrop::active() ? QColor(255, 255, 255, 235) : theme().textPrimary);
    branchLabel_->setPalette(pal);
  };
  syncBranchText();
  connect(&ThemeManager::instance(), &ThemeManager::changed, branchLabel_, syncBranchText);
  headLay->addWidget(branchLabel_, 1);

  auto *minBtn = new IconButton(QStringLiteral("sidebar"), 14, head);
  minBtn->setFixedSize(30, 30);
  minBtn->setRadius(15);
  minBtn->setToolTip(QStringLiteral("Minimize activity panel"));
  minBtn->setAccessibleName(QStringLiteral("Minimize activity panel"));
  connect(minBtn, &QAbstractButton::clicked, this, [this] { setMinimized(true, true); });
  headLay->addWidget(minBtn);
  outer->addWidget(head);

  // ---- List page (scrollable Tasks + Agents + Background Terminals)
  listPage_ = new QWidget(this);
  auto *listRoot = new QVBoxLayout(listPage_);
  listRoot->setContentsMargins(0, 0, 0, 0);
  listRoot->setSpacing(0);

  auto *scroll = new ScrollArea(listPage_);
  scroll->setBackgroundRole(false);
  scroll->viewport()->setAutoFillBackground(false);
  auto *body = new QWidget(scroll);
  body->setAutoFillBackground(false);
  auto *bodyLay = new QVBoxLayout(body);
  bodyLay->setContentsMargins(0, 2, 2, 4);
  bodyLay->setSpacing(12);

  // Tasks section
  auto *todosSec = new QWidget(body);
  auto *todosSecLay = new QVBoxLayout(todosSec);
  todosSecLay->setContentsMargins(0, 0, 0, 0);
  todosSecLay->setSpacing(4);
  todosSecLay->addWidget(new SectionHeaderRow(QStringLiteral("Tasks"), &todosCount_, todosSec));
  todosHost_ = new QWidget(todosSec);
  todosLayout_ = new QVBoxLayout(todosHost_);
  todosLayout_->setContentsMargins(0, 0, 0, 0);
  todosLayout_->setSpacing(4);
  todosSecLay->addWidget(todosHost_);
  bodyLay->addWidget(todosSec);

  // Agents & Swarms section
  auto *agentsSec = new QWidget(body);
  auto *agentsSecLay = new QVBoxLayout(agentsSec);
  agentsSecLay->setContentsMargins(0, 0, 0, 0);
  agentsSecLay->setSpacing(4);
  agentsSecLay->addWidget(new SectionHeaderRow(QStringLiteral("Agents & Swarms"), &agentsCount_, agentsSec));
  agentsHost_ = new QWidget(agentsSec);
  agentsLayout_ = new QVBoxLayout(agentsHost_);
  agentsLayout_->setContentsMargins(0, 0, 0, 0);
  agentsLayout_->setSpacing(4);
  agentsSecLay->addWidget(agentsHost_);
  bodyLay->addWidget(agentsSec);

  // Background Terminals section
  auto *termsSec = new QWidget(body);
  auto *termsSecLay = new QVBoxLayout(termsSec);
  termsSecLay->setContentsMargins(0, 0, 0, 0);
  termsSecLay->setSpacing(4);
  termsSecLay->addWidget(new SectionHeaderRow(QStringLiteral("Background Tasks"), &terminalsCount_, termsSec));
  terminalsHost_ = new QWidget(termsSec);
  terminalsLayout_ = new QVBoxLayout(terminalsHost_);
  terminalsLayout_->setContentsMargins(0, 0, 0, 0);
  terminalsLayout_->setSpacing(4);
  termsSecLay->addWidget(terminalsHost_);
  bodyLay->addWidget(termsSec);

  bodyLay->addStretch(1);
  scroll->setWidget(body);
  body->setAutoFillBackground(false);
  QPalette clearPal;
  clearPal.setColor(QPalette::Window, Qt::transparent);
  body->setPalette(clearPal);
  scroll->viewport()->setAutoFillBackground(false);
  scroll->viewport()->setPalette(clearPal);
  listRoot->addWidget(scroll, 1);
  outer->addWidget(listPage_, 1);

  // ---- Terminal Output page (Antigravity-style inline terminal output)
  terminalPage_ = new QWidget(this);
  auto *termLay = new QVBoxLayout(terminalPage_);
  termLay->setContentsMargins(2, 0, 2, 2);
  termLay->setSpacing(8);

  auto *termTop = new QHBoxLayout;
  termTop->setContentsMargins(0, 0, 0, 0);
  termTop->setSpacing(6);
  auto *backBtn = new IconButton(QStringLiteral("arrow-left"), 14, terminalPage_);
  backBtn->setFixedSize(26, 26);
  backBtn->setRadius(13);
  backBtn->setToolTip(QStringLiteral("Back to list"));
  connect(backBtn, &QAbstractButton::clicked, this, [this] { closeTerminalOutput(); });
  termTop->addWidget(backBtn);

  termTitle_ = new QLabel(QStringLiteral("Background Task Output"), terminalPage_);
  termTitle_->setFont(uiFont(12, QFont::DemiBold));
  termTop->addWidget(termTitle_, 1);

  auto *stopBtn = new IconButton(QStringLiteral("stop"), 12, terminalPage_);
  stopBtn->setFixedSize(26, 26);
  stopBtn->setRadius(13);
  stopBtn->setTone(Tone::Danger);
  stopBtn->setToolTip(QStringLiteral("Stop process"));
  connect(stopBtn, &QAbstractButton::clicked, this, [this] {
    for (const ActivityTerminalItem &item : terminals_) {
      if (item.key == activeTerminalKey_) {
        emit stopTerminalRequested(item);
        return;
      }
    }
  });
  termStopBtn_ = stopBtn;
  termTop->addWidget(stopBtn);
  termLay->addLayout(termTop);

  termCmd_ = new QLabel(terminalPage_);
  termCmd_->setWordWrap(true);
  termCmd_->setFont(codeFont(11));
  termLay->addWidget(termCmd_);

  termStatus_ = new QLabel(terminalPage_);
  termStatus_->setFont(uiFont(10.5, QFont::Medium));
  termLay->addWidget(termStatus_);

  termOutput_ = new QPlainTextEdit(terminalPage_);
  termOutput_->setReadOnly(true);
  termOutput_->setFrameShape(QFrame::NoFrame);
  termOutput_->setFont(codeFont(11));
  termOutput_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  termOutput_->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  const auto syncTermStyle = [this] {
    const bool glass = backdrop::active();
    const Theme &t = theme();
    QPalette pal;
    pal.setColor(QPalette::WindowText, glass ? QColor(255, 255, 255, 235) : t.textPrimary);
    termTitle_->setPalette(pal);
    QPalette cmdPal;
    cmdPal.setColor(QPalette::WindowText, glass ? QColor(255, 255, 255, 195) : t.textSecondary);
    termCmd_->setPalette(cmdPal);
    QPalette stPal;
    stPal.setColor(QPalette::WindowText, glass ? QColor(255, 255, 255, 155) : t.textMuted);
    termStatus_->setPalette(stPal);
    termOutput_->setStyleSheet(
        QStringLiteral("QPlainTextEdit { background: %1; color: %2; border: none; border-radius: 10px; padding: 8px; }")
            .arg(glass ? QStringLiteral("rgba(255,255,255,10)")
                       : (t.dark ? QStringLiteral("rgba(255,255,255,10)")
                                 : QStringLiteral("rgba(0,0,0,8)")),
                 glass ? QStringLiteral("#ececec") : t.textPrimary.name()));
  };
  syncTermStyle();
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, syncTermStyle);
  termLay->addWidget(termOutput_, 1);

  terminalPage_->hide();
  outer->addWidget(terminalPage_, 1);

  rebuildTodos();
  rebuildAgents();
  rebuildTerminals();
}

void ActivitySidebar::attachOrbHost(QWidget *host)
{
  if (!host || orbHost_ == host) return;
  orbHost_ = host;
  if (orb_) orb_->deleteLater();
  orb_ = new ActivitySplashOrb(host);
  connect(orb_, &ActivitySplashOrb::clicked, this, [this] { setMinimized(false, true); });
  orb_->hide();
  repositionOverlays();
}

void ActivitySidebar::repositionOverlays()
{
  if (orb_) orb_->repositionInParent();
  if (parentWidget() && !parentWidget()->layout()) {
    const QSize ps = parentWidget()->size();
    const int top = qMax(4, topInset_);
    const int h = qMax(120, ps.height() - top - 8);
    setGeometry(ps.width() - targetWidth_ - 6, top, targetWidth_, h);
    if (isVisible()) raise();
  }
}

void ActivitySidebar::setBranch(const QString &branch)
{
  branch_ = branch.trimmed();
  if (branchLabel_)
    branchLabel_->setText(branch_.isEmpty() ? QStringLiteral("Activity") : branch_);
}

bool ActivitySidebar::hasContent() const
{
  return !todos_.isEmpty() || !agents_.isEmpty() || !terminals_.isEmpty();
}

void ActivitySidebar::detectStateTransitions(const QJsonArray &oldTodos, const QJsonArray &newTodos,
                                             const QVector<ActivityAgentItem> &oldAgents,
                                             const QVector<ActivityAgentItem> &newAgents)
{
  if (!hasInitializedState_) {
    hasInitializedState_ = true;
    return;
  }
  auto countTodos = [](const QJsonArray &arr, const QString &st) {
    int n = 0;
    for (const QJsonValue &v : arr)
      if (v.toObject().value(QStringLiteral("status")).toString() == st) ++n;
    return n;
  };
  const int oldTodoDone = countTodos(oldTodos, QStringLiteral("completed"));
  const int newTodoDone = countTodos(newTodos, QStringLiteral("completed"));
  const int oldTodoRun = countTodos(oldTodos, QStringLiteral("in_progress"));
  const int newTodoRun = countTodos(newTodos, QStringLiteral("in_progress"));

  int oldAgRun = 0, oldAgDone = 0, newAgRun = 0, newAgDone = 0;
  for (const auto &a : oldAgents) {
    if (a.status == QStringLiteral("running")) ++oldAgRun;
    else if (a.status == QStringLiteral("completed")) ++oldAgDone;
  }
  for (const auto &a : newAgents) {
    if (a.status == QStringLiteral("running")) ++newAgRun;
    else if (a.status == QStringLiteral("completed")) ++newAgDone;
  }

  if (newAgents.size() > oldAgents.size() || newAgRun > oldAgRun) {
    notifyEvent(ActivityEventKind::AgentDeployed, QStringLiteral("New agent deployed"));
  } else if (newAgDone > oldAgDone) {
    if (newAgRun == 0 && !newAgents.isEmpty())
      notifyEvent(ActivityEventKind::AllAgentsCompleted, QStringLiteral("All agents completed"));
    else
      notifyEvent(ActivityEventKind::AgentCompleted, QStringLiteral("Agent completed"));
  } else if (newTodoDone > oldTodoDone) {
    if (newTodoDone == newTodos.size() && !newTodos.isEmpty())
      notifyEvent(ActivityEventKind::AllTasksCompleted, QStringLiteral("All tasks completed"));
    else
      notifyEvent(ActivityEventKind::TaskCompleted, QStringLiteral("Task completed"));
  } else if (newTodoRun > oldTodoRun || newTodos.size() > oldTodos.size()) {
    notifyEvent(ActivityEventKind::TaskStarted, QStringLiteral("Task started"));
  }
}

void ActivitySidebar::setTodos(const QJsonArray &todos)
{
  const QJsonArray old = todos_;
  if (old == todos) return;
  todos_ = todos;
  rebuildTodos();
  detectStateTransitions(old, todos_, agents_, agents_);
  updateOrbBadge();
}

void ActivitySidebar::setAgents(const QVector<ActivityAgentItem> &agents)
{
  bool same = (agents_.size() == agents.size());
  if (same) {
    for (int i = 0; i < agents.size(); ++i) {
      if (agents_[i].sessionId != agents[i].sessionId
          || agents_[i].status != agents[i].status
          || agents_[i].label != agents[i].label
          || agents_[i].action != agents[i].action) {
        same = false;
        break;
      }
    }
  }
  if (same) return;
  const QVector<ActivityAgentItem> old = agents_;
  agents_ = agents;
  rebuildAgents();
  detectStateTransitions(todos_, todos_, old, agents_);
  updateOrbBadge();
}

void ActivitySidebar::setTerminals(const QVector<ActivityTerminalItem> &terminals)
{
  terminals_ = terminals;
  rebuildTerminals();
  if (!activeTerminalKey_.isEmpty()) refreshTerminalOutput();
  updateOrbBadge();
}

void ActivitySidebar::updateOrbBadge()
{
  if (!orb_) return;
  int active = 0;
  for (const auto &a : agents_)
    if (a.status == QStringLiteral("running")) ++active;
  for (const auto &t : terminals_)
    if (t.running) ++active;
  for (const QJsonValue &v : todos_)
    if (v.toObject().value(QStringLiteral("status")).toString() != QStringLiteral("completed"))
      ++active;
  orb_->setBadgeCount(active);
}

void ActivitySidebar::setOverlaysSuppressed(bool suppressed)
{
  overlaysSuppressed_ = suppressed;
  if (!orb_) return;
  if (suppressed) {
    orb_->hide();
  } else if (minimized_) {
    orb_->repositionInParent();
    orb_->show();
    orb_->raise();
  }
}

void ActivitySidebar::notifyEvent(ActivityEventKind, const QString &label)
{
  if (minimized_ && orb_ && !overlaysSuppressed_) {
    orb_->setSplashLabel(label);
    orb_->show();
    orb_->repositionInParent();
    orb_->triggerSplash(true);
  }
}

void ActivitySidebar::showSplashBurst(const QPointF &centerGlobal)
{
  if (!orbHost_) return;
  const QPointF local = orbHost_->mapFromGlobal(centerGlobal.toPoint());
  const QColor c = backdrop::active() ? backdrop::accent()
                                      : (theme().dark ? QColor(220, 220, 232) : theme().violet);
  new WaterSplashOverlay(orbHost_, local, c);
}

void ActivitySidebar::hideAll()
{
  hide();
  if (orb_) orb_->hide();
}

void ActivitySidebar::setMinimized(bool minimized, bool animate)
{
  if (minimized_ == minimized) return;
  minimized_ = minimized;
  if (minimized) {
    hide();
    if (orb_) {
      if (!overlaysSuppressed_) {
        orb_->repositionInParent();
        orb_->show();
        orb_->raise();
        if (animate) {
          orb_->triggerSplash(true);
          const QPointF globalCenter = orb_->mapToGlobal(QPoint(orb_->width() - 32, orb_->height() - 32));
          showSplashBurst(globalCenter);
        }
      }
    }
  } else {
    if (orb_) {
      if (animate) {
        const QPointF globalCenter = orb_->mapToGlobal(QPoint(orb_->width() - 32, orb_->height() - 32));
        showSplashBurst(globalCenter);
      }
      orb_->hide();
    }
    repositionOverlays();
    show();
    raise();
  }
  emit minimizedChanged(minimized_);
}

void ActivitySidebar::rebuildTodos()
{
  while (todosLayout_->count() > 0) {
    QLayoutItem *it = todosLayout_->takeAt(0);
    if (it->widget()) it->widget()->deleteLater();
    delete it;
  }
  int done = 0;
  for (const QJsonValue &v : todos_) {
    const QJsonObject obj = v.toObject();
    const QString st = obj.value(QStringLiteral("status")).toString();
    if (st == QStringLiteral("completed")) ++done;
    const QString text = obj.value(QStringLiteral("content")).toString(
        obj.value(QStringLiteral("text")).toString());

    auto *row = new ClickableRow(todosHost_);
    auto *lay = new QHBoxLayout(row);
    lay->setContentsMargins(9, 7, 9, 7);
    lay->setSpacing(8);
    lay->addWidget(new StatusGlyph(st, row), 0, Qt::AlignTop);
    auto *lbl = new QLabel(text, row);
    lbl->setWordWrap(true);
    lbl->setFont(uiFont(11.5, st == QStringLiteral("in_progress") ? QFont::Medium : QFont::Normal));
    QPalette pal;
    const bool glass = backdrop::active();
    pal.setColor(QPalette::WindowText,
                 st == QStringLiteral("completed")
                     ? (glass ? QColor(255, 255, 255, 130) : theme().textMuted)
                     : (glass ? QColor(255, 255, 255, 228) : theme().textPrimary));
    lbl->setPalette(pal);
    lay->addWidget(lbl, 1);
    todosLayout_->addWidget(row);
  }
  if (todos_.isEmpty()) {
    auto *empty = new QLabel(QStringLiteral("No active tasks"), todosHost_);
    empty->setFont(uiFont(11));
    empty->setContentsMargins(8, 2, 8, 2);
    QPalette pal;
    pal.setColor(QPalette::WindowText,
                 backdrop::active() ? QColor(255, 255, 255, 120) : theme().textMuted);
    empty->setPalette(pal);
    todosLayout_->addWidget(empty);
  }
  if (todosCount_) {
    todosCount_->setText(todos_.isEmpty() ? QString()
                                          : QStringLiteral("%1/%2").arg(done).arg(todos_.size()));
  }
}

void ActivitySidebar::rebuildAgents()
{
  while (agentsLayout_->count() > 0) {
    QLayoutItem *it = agentsLayout_->takeAt(0);
    if (it->widget()) it->widget()->deleteLater();
    delete it;
  }
  int running = 0;
  for (const ActivityAgentItem &item : agents_) {
    if (item.status == QStringLiteral("running")) ++running;
    auto *row = new ClickableRow(agentsHost_);
    row->onClick = [this, id = item.sessionId] {
      if (!id.isEmpty()) emit openAgentRequested(id);
    };
    auto *lay = new QHBoxLayout(row);
    lay->setContentsMargins(9, 7, 9, 7);
    lay->setSpacing(8);
    auto *icon = new QLabel(row);
    icon->setFixedSize(16, 16);
    icon->setPixmap(iconPixmap(item.isSwarm ? QStringLiteral("sparkles") : QStringLiteral("bot"),
                               14, backdrop::active() ? QColor(255, 255, 255, 210) : theme().textSecondary));
    lay->addWidget(icon, 0, Qt::AlignTop);

    auto *col = new QVBoxLayout;
    col->setSpacing(1);
    auto *title = new QLabel(item.label.isEmpty() ? item.role : item.label, row);
    title->setWordWrap(false);
    title->setFont(uiFont(11.5, QFont::Medium));
    QPalette tpal;
    tpal.setColor(QPalette::WindowText,
                  backdrop::active() ? QColor(255, 255, 255, 232) : theme().textPrimary);
    title->setPalette(tpal);
    col->addWidget(title);

    const QString subText = item.action.isEmpty() ? item.status : item.action;
    auto *sub = new QLabel(subText, row);
    sub->setWordWrap(true);
    sub->setFont(uiFont(10));
    QPalette spal;
    spal.setColor(QPalette::WindowText,
                  backdrop::active() ? QColor(255, 255, 255, 145) : theme().textMuted);
    sub->setPalette(spal);
    col->addWidget(sub);
    lay->addLayout(col, 1);

    lay->addWidget(new StatusGlyph(item.status, row), 0, Qt::AlignVCenter);
    agentsLayout_->addWidget(row);
  }
  if (agents_.isEmpty()) {
    auto *empty = new QLabel(QStringLiteral("No running agents"), agentsHost_);
    empty->setFont(uiFont(11));
    empty->setContentsMargins(8, 2, 8, 2);
    QPalette pal;
    pal.setColor(QPalette::WindowText,
                 backdrop::active() ? QColor(255, 255, 255, 120) : theme().textMuted);
    empty->setPalette(pal);
    agentsLayout_->addWidget(empty);
  }
  if (agentsCount_) {
    agentsCount_->setText(agents_.isEmpty() ? QString()
                                            : (running > 0 ? QStringLiteral("%1 live").arg(running)
                                                           : QString::number(agents_.size())));
  }
}

void ActivitySidebar::rebuildTerminals()
{
  while (terminalsLayout_->count() > 0) {
    QLayoutItem *it = terminalsLayout_->takeAt(0);
    if (it->widget()) it->widget()->deleteLater();
    delete it;
  }
  int running = 0;
  for (const ActivityTerminalItem &item : terminals_) {
    if (item.running) ++running;
    auto *row = new ClickableRow(terminalsHost_);
    row->onClick = [this, item] {
      if (item.isMainTerminal) {
        emit openMainTerminalRequested();
      } else {
        openTerminalOutput(item);
      }
    };
    auto *lay = new QHBoxLayout(row);
    lay->setContentsMargins(9, 7, 9, 7);
    lay->setSpacing(8);
    auto *icon = new QLabel(row);
    icon->setFixedSize(16, 16);
    icon->setPixmap(iconPixmap(QStringLiteral("terminal"), 13,
                               backdrop::active() ? QColor(255, 255, 255, 200) : theme().textSecondary));
    lay->addWidget(icon, 0, Qt::AlignTop);

    auto *col = new QVBoxLayout;
    col->setSpacing(1);
    const QString shown = item.title.isEmpty() ? item.command : item.title;
    auto *title = new QLabel(shown.trimmed(), row);
    title->setWordWrap(false);
    title->setFont(uiFont(11.5, QFont::Medium));
    QPalette tpal;
    tpal.setColor(QPalette::WindowText,
                  backdrop::active() ? QColor(255, 255, 255, 228) : theme().textPrimary);
    title->setPalette(tpal);
    col->addWidget(title);

    auto *sub = new QLabel(item.running ? QStringLiteral("running") : QStringLiteral("finished"), row);
    sub->setFont(uiFont(10));
    QPalette spal;
    spal.setColor(QPalette::WindowText,
                  backdrop::active() ? QColor(255, 255, 255, 140) : theme().textMuted);
    sub->setPalette(spal);
    col->addWidget(sub);
    lay->addLayout(col, 1);

    lay->addWidget(new StatusGlyph(item.running ? QStringLiteral("running") : QStringLiteral("completed"), row),
                   0, Qt::AlignVCenter);
    terminalsLayout_->addWidget(row);
  }
  if (terminals_.isEmpty()) {
    auto *empty = new QLabel(QStringLiteral("No background terminals"), terminalsHost_);
    empty->setFont(uiFont(11));
    empty->setContentsMargins(8, 2, 8, 2);
    QPalette pal;
    pal.setColor(QPalette::WindowText,
                 backdrop::active() ? QColor(255, 255, 255, 120) : theme().textMuted);
    empty->setPalette(pal);
    terminalsLayout_->addWidget(empty);
  }
  if (terminalsCount_) {
    terminalsCount_->setText(terminals_.isEmpty() ? QString()
                                                  : (running > 0 ? QStringLiteral("%1 live").arg(running)
                                                                 : QString::number(terminals_.size())));
  }
}

void ActivitySidebar::openTerminalOutput(const ActivityTerminalItem &item)
{
  activeTerminalKey_ = item.key;
  listPage_->hide();
  terminalPage_->show();
  refreshTerminalOutput();
}

void ActivitySidebar::closeTerminalOutput()
{
  activeTerminalKey_.clear();
  terminalPage_->hide();
  listPage_->show();
}

void ActivitySidebar::refreshTerminalOutput()
{
  for (const ActivityTerminalItem &item : terminals_) {
    if (item.key != activeTerminalKey_) continue;
    termTitle_->setText(item.title.isEmpty() ? QStringLiteral("Background Task Output") : item.title);
    termCmd_->setText(item.command);
    termStatus_->setText(item.running ? QStringLiteral("Running") : QStringLiteral("Exited"));
    if (termStopBtn_) termStopBtn_->setVisible(item.running);
    const bool atBottom = !termOutput_->verticalScrollBar()
        || termOutput_->verticalScrollBar()->value()
            >= termOutput_->verticalScrollBar()->maximum() - 4;
    termOutput_->setPlainText(item.output.isEmpty()
                                  ? QStringLiteral("(no output yet)")
                                  : item.output);
    if (atBottom && termOutput_->verticalScrollBar())
      termOutput_->verticalScrollBar()->setValue(termOutput_->verticalScrollBar()->maximum());
    return;
  }
  closeTerminalOutput();
}

void ActivitySidebar::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const QRectF card(4.0, 4.0, qMax<qreal>(0, width() - 12.0), qMax<qreal>(0, height() - 12.0));
  if (backdrop::active()) {
    backdrop::paintGlass(this, p, card, 16, backdrop::TintPanel);
  } else {
    p.setPen(QPen(t.border, 1));
    // A panel like the sidebar: chrome tier in dark charcoal, recessed in light.
    p.setBrush(t.dark ? t.bgContainer : t.bgSubtle);
    p.drawRoundedRect(card, 16, 16);
  }
}

void ActivitySidebar::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  repositionOverlays();
}

} // namespace lazycoder

#include "ui/settingsdialog.h"

#include "service/serviceclient.h"

#include "agent/externalagent.h"
#include "agent/mcpauth.h"
#include "agent/mcpimport.h"
#include "agent/mcpregistry.h"
#include "agent/memorystore.h"
#include "agent/skilldraft.h"
#include "agent/skillinstallmanager.h"
#include "agent/skills.h"
#include "agent/swarm.h"
#include "core/backgroundgenerator.h"
#include "core/backgroundstore.h"
#include "core/logger.h"
#include "core/hig.h"
#include "core/paths.h"
#include "core/permissions.h"
#include "core/theme.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "ui/glasspaint.h"
#include "ui/authwindow.h"
#include "ui/glassbutton.h"
#include "ui/glassdialog.h"
#include "ui/icons.h"
#include "ui/modelcatalog.h"
#include "ui/skilldialog.h"
#include "ui/widgets.h"
#include "ui/glass_prompts.h"

#include <QAbstractButton>
#include <QAbstractListModel>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QStandardPaths>
#include <QProcess>
#include <QFileDialog>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include <QEasingCurve>
#include <QLineF>
#include <QTextCursor>
#include <QAbstractAnimation>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <tuple>
#include <QListView>
#include <QMessageBox>
#include <QMouseEvent>
#include <QOperatingSystemVersion>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSpinBox>
#include <QSlider>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QFontMetrics>
#include <QImage>
#include <QImageReader>
#include <QPixmap>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSysInfo>
#include <QTextDocumentFragment>
#include <QTextEdit>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>
#include <QUrl>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>

namespace lazycoder {

namespace {

constexpr int kNavWidth = 208;
constexpr int kColumnMax = 700;
constexpr int kFieldWidth = 320;
constexpr int kHeaderHeight = 60;
constexpr int kFooterHeight = 48;
constexpr char kPlaywrightMcpVersion[] = "0.0.88";
constexpr char kChromeDevtoolsMcpVersion[] = "1.17.0";

bool validateMcpServerEntry(const QString &name, const QJsonValue &value, QString *error)
{
  auto fail = [error](const QString &text) {
    if (error) *error = text;
    return false;
  };
  if (name.trimmed().isEmpty()) return fail(QStringLiteral("Enter a name."));
  if (!value.isObject()) return fail(QStringLiteral("Each server must be a JSON object."));
  const QJsonObject entry = value.toObject();
  const QString command = entry.value(QStringLiteral("command")).toString().trimmed();
  const QString url = entry.value(QStringLiteral("url")).toString().trimmed();
  if (entry.contains(QStringLiteral("command")) && !entry.value(QStringLiteral("command")).isString())
    return fail(QStringLiteral("\"command\" must be a string."));
  if (entry.contains(QStringLiteral("url")) && !entry.value(QStringLiteral("url")).isString())
    return fail(QStringLiteral("\"url\" must be a string."));
  if (command.isEmpty() && url.isEmpty()) return fail(QStringLiteral("Enter a command."));
  if (!url.isEmpty() && !url.startsWith(QStringLiteral("http://"))
      && !url.startsWith(QStringLiteral("https://")))
    return fail(QStringLiteral("\"url\" must start with http:// or https://."));
  if (entry.contains(QStringLiteral("type"))
      && !entry.value(QStringLiteral("type")).isString())
    return fail(QStringLiteral("\"type\" must be a string."));
  if (entry.contains(QStringLiteral("transport"))) {
    const QJsonValue transport = entry.value(QStringLiteral("transport"));
    if (!transport.isString()) return fail(QStringLiteral("\"transport\" must be a string."));
    const QString mode = transport.toString();
    if (mode != QStringLiteral("stdio") && mode != QStringLiteral("http")
        && mode != QStringLiteral("streamable-http") && mode != QStringLiteral("sse")
        && mode != QStringLiteral("http+sse"))
      return fail(QStringLiteral("\"transport\" must be \"stdio\", \"http\", \"streamable-http\", "
                                 "\"sse\" or \"http+sse\"."));
  }
  if (entry.contains(QStringLiteral("args"))) {
    const QJsonValue args = entry.value(QStringLiteral("args"));
    if (!args.isArray()) return fail(QStringLiteral("\"args\" must be a list."));
    for (const QJsonValue &arg : args.toArray())
      if (!arg.isString()) return fail(QStringLiteral("\"args\" must contain only strings."));
  }
  if (entry.contains(QStringLiteral("env"))) {
    const QJsonValue env = entry.value(QStringLiteral("env"));
    if (!env.isObject()) return fail(QStringLiteral("\"env\" must be an object."));
    const QJsonObject envObject = env.toObject();
    for (auto envIt = envObject.constBegin(); envIt != envObject.constEnd(); ++envIt)
      if (!envIt.value().isString()) return fail(QStringLiteral("\"env\" values must be strings."));
  }
  if (entry.contains(QStringLiteral("headers"))) {
    const QJsonValue headers = entry.value(QStringLiteral("headers"));
    if (!headers.isObject()) return fail(QStringLiteral("\"headers\" must be an object."));
    const QJsonObject headerObject = headers.toObject();
    for (auto it = headerObject.constBegin(); it != headerObject.constEnd(); ++it)
      if (!it.value().isString()) return fail(QStringLiteral("\"headers\" values must be strings."));
  }
  if (entry.contains(QStringLiteral("authType"))) {
    const QJsonValue authType = entry.value(QStringLiteral("authType"));
    if (!authType.isString()) return fail(QStringLiteral("\"authType\" must be a string."));
    const QString mode = authType.toString().trimmed().toLower();
    if (!mode.isEmpty() && mode != QStringLiteral("oauth") && mode != QStringLiteral("api-key")
        && mode != QStringLiteral("bearer") && mode != QStringLiteral("none"))
      return fail(QStringLiteral("\"authType\" must be \"oauth\", \"api-key\", \"bearer\" or \"none\"."));
  }
  if (entry.contains(QStringLiteral("auth"))
      && !entry.value(QStringLiteral("auth")).isObject())
    return fail(QStringLiteral("\"auth\" must be an object."));
  if (entry.contains(QStringLiteral("secretHeaders"))) {
    const QJsonValue names = entry.value(QStringLiteral("secretHeaders"));
    if (!names.isArray()) return fail(QStringLiteral("\"secretHeaders\" must be a list."));
    for (const QJsonValue &value : names.toArray())
      if (!value.isString()) return fail(QStringLiteral("\"secretHeaders\" must contain only strings."));
  }
  if (entry.contains(QStringLiteral("oauthScopes"))) {
    const QJsonValue scopes = entry.value(QStringLiteral("oauthScopes"));
    if (!scopes.isArray()) return fail(QStringLiteral("\"oauthScopes\" must be a list."));
    for (const QJsonValue &value : scopes.toArray())
      if (!value.isString()) return fail(QStringLiteral("\"oauthScopes\" must contain only strings."));
  }
  return true;
}

bool validateMcpServerMap(const QJsonObject &root, QString *error)
{
  for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
    if (!validateMcpServerEntry(it.key(), it.value(), error)) return false;
  }
  if (error) error->clear();
  return true;
}

QString mcpStatusText(const QString &status, bool approvalRequired, bool signedIn)
{
  if (status == QStringLiteral("ready") || status == QStringLiteral("connected"))
    return QStringLiteral("Connected");
  if (status == QStringLiteral("authorizing"))
    return QStringLiteral("Waiting for browser sign-in");
  if (status == QStringLiteral("refreshing"))
    return QStringLiteral("Refreshing sign-in");
  if (status == QStringLiteral("needs-auth"))
    return QStringLiteral("Needs sign-in");
  if (status == QStringLiteral("connecting"))
    return QStringLiteral("Connecting");
  if (approvalRequired && !signedIn) return QStringLiteral("Needs setup");
  return signedIn ? QStringLiteral("Signed in") : QStringLiteral("Needs sign-in");
}

QString cssColor(const QColor &color)
{
  if (color.alpha() == 255) return color.name(QColor::HexRgb);
  return QStringLiteral("rgba(%1,%2,%3,%4)")
      .arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
}

QString buildSettingsStyle(const Theme &t)
{
  QString q = QStringLiteral(
      "QWidget{color:@text;}"
      "QLineEdit,QComboBox,QSpinBox,QDoubleSpinBox,QPlainTextEdit,QTextEdit{"
      "background:@field;border:@fieldBorder;border-radius:8px;padding:4px 8px;"
      "color:@text;selection-background-color:@violet;selection-color:@ink;}"
      "QLineEdit:focus,QComboBox:focus,QSpinBox:focus,QDoubleSpinBox:focus,"
      "QPlainTextEdit:focus,QTextEdit:focus{border:1px solid @violet;}"
      "QComboBox::drop-down{border:0;width:20px;}"
      "QComboBox QAbstractItemView{background:@popupBg;border:@popupBorder;color:@text;"
      "selection-background-color:@soft;selection-color:@text;}"
      "QPushButton{background:@field;border:@fieldBorder;border-radius:8px;"
      "padding:5px 10px;color:@text;}"
      "QPushButton:hover{border:@hoverBorder;background:@hoverBg;}"
      "QPushButton:focus{border:1px solid @violet;}"
      "QPushButton[role=\"primary\"]{background:@violet;border:none;color:@ink;"
      "font-weight:600;}"
      "QPushButton[role=\"primary\"]:hover{background:@violetHover;border:none;}"
      "QPushButton[role=\"primary\"]:disabled{background:@soft;border:none;color:@muted;}"
      "QPushButton[role=\"danger\"]{color:@red;}"
      "QPushButton:disabled{color:@muted;}"
      "QPushButton[flat=\"true\"]{background:transparent;border:0;padding:2px 4px;}"
      "QPushButton[flat=\"true\"]:hover{border:0;color:@violet;}"
      "QScrollArea{background:transparent;border:0;}"
      "QScrollBar:vertical{width:8px;background:transparent;margin:0;}"
      "QScrollBar::handle:vertical{background:@line;border-radius:4px;min-height:30px;}"
      "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}"
      "QListWidget#settingsNav{background:transparent;border:0;outline:0;}"
      "QListWidget#settingsRolesList{background:@field;border:@fieldBorder;"
      "border-radius:8px;padding:4px;color:@text;}"
      "QListWidget#settingsRolesList::item{padding:4px 6px;border-radius:5px;}"
      "QListWidget#settingsRolesList::item:selected{background:@soft;color:@text;}"
      "QCheckBox{color:@text;spacing:8px;}"
      "QSlider::groove:horizontal{height:4px;background:@line;border-radius:2px;}"
      "QSlider::sub-page:horizontal{background:@violet;border-radius:2px;}"
      "QSlider::handle:horizontal{background:@violetHover;width:14px;margin:-5px 0;"
      "border-radius:7px;}"
      "#seg{background:@field;border:@fieldBorder;border-radius:8px;}"
      "#seg QPushButton{border:0;background:transparent;padding:4px 14px;border-radius:6px;}"
      "#seg QPushButton:checked{background:@violet;color:@ink;font-weight:500;}"
      "QLabel[role=\"title\"]{color:@text;}"
      "QLabel[role=\"subtitle\"]{color:@muted;}"
      "QLabel[role=\"section\"]{color:@text;}"
      "QLabel[role=\"body\"]{color:@text;}"
      "QPushButton[role=\"muted\"]{color:@muted;}"
      "#permissionRiskCard{background:@dangerSoft;border-radius:8px;}"
      "QWidget#settingsNotice{background:@bgSubtle;border-radius:8px;}"
      "QLabel[role=\"muted\"]{color:@muted;}"
      "QLabel[role=\"accent\"]{color:@violet;}"
      "QLabel[role=\"error\"]{color:@red;}");
  const bool glass = backdrop::active();
  const QString inkRgb = QStringLiteral("255,255,255");
  const QColor accent = glass ? backdrop::accent() : t.violet;
  const QString accentRgb =
      QStringLiteral("%1,%2,%3").arg(accent.red()).arg(accent.green()).arg(accent.blue());
  const QVector<QPair<QString, QString>> tokens{
      {QStringLiteral("@fieldBorder"), glass ? QStringLiteral("none")
                                             : QStringLiteral("1px solid %1").arg(cssColor(t.border))},
      {QStringLiteral("@hoverBorder"), glass ? QStringLiteral("none")
                                             : QStringLiteral("1px solid %1").arg(cssColor(t.violet))},
      {QStringLiteral("@hoverBg"), glass ? QStringLiteral("rgba(255,255,255,22)")
                                         : cssColor(t.bgSubtle)},
      {QStringLiteral("@popupBg"), glass ? QStringLiteral("rgba(18,16,18,225)")
                                         : cssColor(t.bgContainer)},
      {QStringLiteral("@popupBorder"), glass ? QStringLiteral("1px solid rgba(255,255,255,26)")
                                             : QStringLiteral("1px solid %1").arg(cssColor(t.border))},
      {QStringLiteral("@violetHover"), glass ? cssColor(accent.lighter(115))
                                             : cssColor(t.violetHover)},
      {QStringLiteral("@violet"), glass ? cssColor(accent) : cssColor(t.violet)},
      {QStringLiteral("@borderStrong"), cssColor(t.borderStrong)},
      {QStringLiteral("@muted"), cssColor(t.textMuted)},
      {QStringLiteral("@field"), glass ? QStringLiteral("rgba(%1,18)").arg(inkRgb)
                                       : cssColor(t.bgSubtle)},
      {QStringLiteral("@text"), cssColor(t.textPrimary)},
      {QStringLiteral("@soft"), glass ? QStringLiteral("rgba(%1,48)").arg(accentRgb)
                                      : cssColor(t.violetSoft)},
      {QStringLiteral("@side"), glass ? QStringLiteral("rgba(%1,10)").arg(inkRgb)
                                      : cssColor(t.bgSubtle)},
      {QStringLiteral("@line"), glass ? QStringLiteral("rgba(%1,32)").arg(inkRgb)
                                      : cssColor(t.border)},
      {QStringLiteral("@ink"), cssColor(t.violetFg)},
      {QStringLiteral("@red"), cssColor(t.danger)},
      {QStringLiteral("@dangerSoft"), cssColor(t.dangerSoft)},
      {QStringLiteral("@bgSubtle"), glass ? QStringLiteral("rgba(%1,14)").arg(inkRgb)
                                          : cssColor(t.bgSubtle)},
      {QStringLiteral("@bg"), glass ? QStringLiteral("rgba(%1,40)").arg(inkRgb)
                                    : cssColor(t.bgLayout)},
  };
  for (const auto &token : tokens) q.replace(token.first, token.second);
  return q;
}

QLabel *roleLabel(const QString &text, const char *role)
{
  auto *label = new QLabel(text);
  label->setProperty("role", QString::fromLatin1(role));
  return label;
}

QLabel *titleLabel(const QString &text)
{
  auto *label = roleLabel(text, "title");
  label->setFont(uiFont(22, QFont::DemiBold));
  label->setTextFormat(Qt::PlainText);
  return label;
}

QLabel *subtitleLabel(const QString &text)
{
  auto *label = roleLabel(text, "subtitle");
  label->setFont(uiFont(12));
  label->setWordWrap(true);
  label->setTextFormat(Qt::PlainText);
  return label;
}

QLabel *mutedLabel(const QString &text)
{
  auto *label = roleLabel(text, "muted");
  label->setFont(uiFont(12));
  label->setWordWrap(true);
  label->setTextFormat(Qt::PlainText);
  return label;
}

QLabel *errorLabel(const QString &text = QString())
{
  auto *label = roleLabel(text, "error");
  label->setFont(uiFont(12));
  label->setWordWrap(true);
  label->setTextFormat(Qt::PlainText);
  return label;
}

} // namespace

// .switch: 34x20 violet pill when on, 14px knob.
class SwitchButton : public QAbstractButton {
public:
  explicit SwitchButton(QWidget *parent = nullptr) : QAbstractButton(parent)
  {
    setCheckable(true);
    setFixedSize(34, 20);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    timer_.setInterval(16);
    connect(&timer_, &QTimer::timeout, this, [this] {
      const qreal target = isChecked() ? 1.0 : 0.0;
      if (qAbs(knob_ - target) < 0.08) {
        knob_ = target;
        timer_.stop();
      } else {
        knob_ += (target - knob_) * 0.4;
      }
      update();
    });
    connect(this, &QAbstractButton::toggled, this, [this](bool) { timer_.start(); });
    repaintOnThemeChange(this);
  }

  void initChecked(bool on)
  {
    setChecked(on);
    knob_ = on ? 1.0 : 0.0;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF track(0, 0, 34, 20);
    if (isChecked()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.violet);
      painter.drawRoundedRect(track, 10, 10);
    } else if (!backdrop::surface(this, painter, track, 10, backdrop::Level::Control)) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.border);
      painter.drawRoundedRect(track, 10, 10);
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(isChecked() ? t.violetFg : t.textMuted);
    painter.drawEllipse(QRectF(3 + knob_ * 14, 3, 14, 14));
    if (hasFocus()) {
      painter.setPen(QPen(t.violetFocus, 1.5));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(QRectF(0.75, 0.75, 32.5, 18.5), 9.5, 9.5);
    }
  }

private:
  QTimer timer_;
  qreal knob_ = 0.0;
};

class IntegrationWizardProgress : public QWidget {
public:
  explicit IntegrationWizardProgress(QWidget *parent = nullptr) : QWidget(parent)
  {
    setObjectName(QStringLiteral("integrationWizardProgress"));
    setFixedHeight(56);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }
  void setStep(int step)
  {
    const int next = qBound(0, step, 2);
    if (next == step_) return;
    step_ = next;
    update();
  }
  int step() const { return step_; }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QStringList labels{QStringLiteral("Details"), QStringLiteral("Verify"),
                             QStringLiteral("Connected")};
    const qreal stepW = width() / 3.0;
    const qreal cy = 17;
    const qreal start = stepW / 2.0;
    const qreal end = width() - stepW / 2.0;
    p.setPen(QPen(t.border, 2));
    p.drawLine(QPointF(start, cy), QPointF(end, cy));
    if (step_ > 0) {
      const qreal current = start + (end - start) * (step_ / 2.0);
      p.setPen(QPen(t.violet, 2.5));
      p.drawLine(QPointF(start, cy), QPointF(current, cy));
    }
    for (int i = 0; i < 3; ++i) {
      const qreal cx = stepW * i + stepW / 2.0;
      const bool done = i < step_;
      const bool active = i == step_;
      const QRectF circle(cx - 10, cy - 10, 20, 20);
      if (active) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(t.violet.red(), t.violet.green(), t.violet.blue(), 45));
        p.drawEllipse(circle.adjusted(-5, -5, 5, 5));
      }
      if (done || active) {
        p.setPen(Qt::NoPen);
        p.setBrush(done ? t.success : t.violet);
        p.drawEllipse(circle);
      } else {
        p.setPen(QPen(t.border, 1.5));
        p.setBrush(t.bgContainer);
        p.drawEllipse(circle);
      }
      if (done) {
        p.setPen(QPen(t.violetFg, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(cx - 4.5, cy), QPointF(cx - 1.5, cy + 3));
        p.drawLine(QPointF(cx - 1.5, cy + 3), QPointF(cx + 5, cy - 4));
      } else {
        QFont f = uiFont(11, active ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        p.setPen(active ? t.violetFg : t.textMuted);
        p.drawText(QRectF(cx - 10, cy - 10, 20, 20), Qt::AlignCenter,
                   QString::number(i + 1));
      }
      QFont labelFont = uiFont(11, active ? QFont::DemiBold : QFont::Normal);
      p.setFont(labelFont);
      p.setPen(active ? t.textPrimary : (done ? t.textSecondary : t.textMuted));
      p.drawText(QRectF(stepW * i, cy + 16, stepW, 20), Qt::AlignHCenter | Qt::AlignTop,
                 labels.value(i));
    }
  }

private:
  int step_ = 0;
};

class AnimatedCheckWidget : public QWidget {
  Q_OBJECT
  Q_PROPERTY(qreal progress READ progress WRITE setProgress)
public:
  explicit AnimatedCheckWidget(QWidget *parent = nullptr) : QWidget(parent)
  {
    setObjectName(QStringLiteral("integrationSuccessTick"));
    setFixedSize(92, 92);
    setProperty("running", false);
    setAccessibleName(QStringLiteral("Successfully connected"));
  }
  qreal progress() const { return progress_; }
  void setProgress(qreal value)
  {
    progress_ = qBound<qreal>(0.0, value, 1.0);
    update();
  }
  void play()
  {
    setProgress(0.0);
    setProperty("running", true);
    auto *animation = new QPropertyAnimation(this, "progress", this);
    animation->setDuration(680);
    animation->setStartValue(0.0);
    animation->setEndValue(1.0);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    connect(animation, &QPropertyAnimation::finished, this, [this] {
      setProperty("running", false);
      setProgress(1.0);
    });
    animation->start(QAbstractAnimation::DeleteWhenStopped);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF circle(10, 10, 72, 72);
    p.setPen(Qt::NoPen);
    p.setBrush(t.successSoft);
    p.drawEllipse(circle);
    if (progress_ > 0.0) {
      p.setBrush(Qt::NoBrush);
      p.setPen(QPen(t.success, 3.5, Qt::SolidLine, Qt::RoundCap));
      p.drawArc(circle.adjusted(3, 3, -3, -3), 90 * 16, -qRound(360 * 16 * progress_));
    }
    const QPointF a(29, 48), b(42, 61), c(65, 35);
    const qreal len1 = QLineF(a, b).length();
    const qreal len2 = QLineF(b, c).length();
    qreal remaining = (len1 + len2) * progress_;
    if (remaining <= 0.0) return;
    p.setPen(QPen(t.success, 6.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    if (remaining <= len1) {
      const qreal f = remaining / len1;
      p.drawLine(a, QPointF(a.x() + (b.x() - a.x()) * f, a.y() + (b.y() - a.y()) * f));
      return;
    }
    p.drawLine(a, b);
    remaining -= len1;
    const qreal f = qMin<qreal>(1.0, remaining / len2);
    p.drawLine(b, QPointF(b.x() + (c.x() - b.x()) * f, b.y() + (c.y() - b.y()) * f));
  }

private:
  qreal progress_ = 0.0;
};

class IntegrationSpinner : public QWidget {
  Q_OBJECT
  Q_PROPERTY(qreal angle READ angle WRITE setAngle)
public:
  explicit IntegrationSpinner(QWidget *parent = nullptr) : QWidget(parent)
  {
    setObjectName(QStringLiteral("integrationVerifySpinner"));
    setFixedSize(24, 24);
  }
  qreal angle() const { return angle_; }
  void setAngle(qreal value)
  {
    angle_ = value;
    update();
  }
  void start()
  {
    if (animation_ && animation_->state() == QAbstractAnimation::Running) return;
    animation_ = new QPropertyAnimation(this, "angle", this);
    animation_->setDuration(900);
    animation_->setStartValue(0.0);
    animation_->setEndValue(360.0);
    animation_->setLoopCount(-1);
    animation_->start();
  }
  void stop()
  {
    if (animation_) {
      animation_->stop();
      animation_->deleteLater();
      animation_ = nullptr;
    }
  }

protected:
  void showEvent(QShowEvent *event) override
  {
    QWidget::showEvent(event);
    start();
  }
  void hideEvent(QHideEvent *event) override
  {
    QWidget::hideEvent(event);
    stop();
  }
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    p.setPen(QPen(t.violet, 2.6, Qt::SolidLine, Qt::RoundCap));
    const QRectF r(4, 4, 16, 16);
    p.drawArc(r, qRound((90.0 - angle_) * 16.0), qRound(-260.0 * 16.0));
  }

private:
  qreal angle_ = 0.0;
  QPropertyAnimation *animation_ = nullptr;
};

class IntegrationAppCard : public QPushButton {
public:
  IntegrationAppCard(const QString &platform, const QString &title, const QString &description,
                     const QString &logoResource, QWidget *parent = nullptr)
      : QPushButton(parent), platform_(platform), title_(title), description_(description),
        logo_(logoResource)
  {
    QString cap = platform;
    if (!cap.isEmpty()) cap[0] = cap.at(0).toUpper();
    setObjectName(QStringLiteral("integrationAppCard") + cap);
    setFixedHeight(132);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setFlat(true);
    setText(QString());
    setStyleSheet(QStringLiteral("background:transparent;border:0;padding:0;"));
    setProperty("platform", platform);
    repaintOnThemeChange(this);
  }
  void setState(int botCount, int connectedCount, const QString &statusText)
  {
    botCount_ = botCount;
    connectedCount_ = connectedCount;
    statusText_ = statusText;
    setProperty("botCount", botCount);
    setProperty("connectedCount", connectedCount);
    setProperty("statusText", statusText);
    setAccessibleName(title_);
    setAccessibleDescription(statusText);
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool hovered = underMouse();
    const bool pressed = isDown();
    const QRectF bounds = QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75);
    QColor bg = t.bgContainer;
    if (pressed) bg = t.bgSubtle;
    else if (hovered) bg = t.bgSubtle;
    p.setPen(QPen(hovered || hasFocus() ? t.violet : t.border, hovered || hasFocus() ? 1.5 : 1));
    p.setBrush(bg);
    p.drawRoundedRect(bounds, 14, 14);
    if (hovered) {
      p.setPen(Qt::NoPen);
      p.setBrush(QColor(t.violet.red(), t.violet.green(), t.violet.blue(), 18));
      p.drawRoundedRect(bounds, 14, 14);
    }
    const QRectF logoTile(18, 20, 48, 48);
    p.setPen(QPen(t.border, 1));
    p.setBrush(t.bgSubtle);
    p.drawRoundedRect(logoTile, 12, 12);
    if (!logo_.isNull()) {
      const QPixmap scaled = logo_.scaled(30, 30, Qt::KeepAspectRatio, Qt::SmoothTransformation);
      p.drawPixmap(QPointF(logoTile.center().x() - scaled.width() / 2.0,
                           logoTile.center().y() - scaled.height() / 2.0), scaled);
    } else {
      p.setPen(t.violet);
      p.setFont(uiFont(18, QFont::DemiBold));
      p.drawText(logoTile, Qt::AlignCenter, title_.left(1));
    }
    const qreal textX = 82;
    const qreal textWidth = qMax<qreal>(80, width() - textX - 42);
    p.setPen(t.textPrimary);
    p.setFont(uiFont(15, QFont::DemiBold));
    p.drawText(QRectF(textX, 17, textWidth, 24), Qt::AlignLeft | Qt::AlignVCenter, title_);
    p.setPen(t.textMuted);
    p.setFont(uiFont(11));
    p.drawText(QRectF(textX, 43, textWidth, 36), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
               description_);
    const bool anyConnected = connectedCount_ > 0;
    const bool anyBots = botCount_ > 0;
    const QString pillText = statusText_.isEmpty()
        ? (anyBots ? QStringLiteral("%1 bot(s)").arg(botCount_) : QStringLiteral("Not connected"))
        : statusText_;
    QFont pillFont = uiFont(11, QFont::Medium);
    p.setFont(pillFont);
    const int pillWidth = qMin<int>(int(textWidth), p.fontMetrics().horizontalAdvance(pillText) + 32);
    const QRectF pill(textX, 92, pillWidth, 24);
    p.setPen(Qt::NoPen);
    p.setBrush(anyConnected ? t.successSoft : (anyBots ? t.violetSoft : t.bgSubtle));
    p.drawRoundedRect(pill, 12, 12);
    p.setPen(Qt::NoPen);
    p.setBrush(anyConnected ? t.success : (anyBots ? t.violet : t.textMuted));
    p.drawEllipse(QPointF(textX + 13, 104), 3.5, 3.5);
    p.setPen(anyConnected ? t.success : (anyBots ? t.violet : t.textMuted));
    p.drawText(pill.adjusted(22, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, pillText);
    const qreal cx = width() - 24;
    const qreal cy = height() / 2.0;
    p.setPen(QPen(hovered ? t.violet : t.textMuted, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawLine(QPointF(cx - 3, cy - 6), QPointF(cx + 3, cy));
    p.drawLine(QPointF(cx + 3, cy), QPointF(cx - 3, cy + 6));
  }

private:
  QString platform_;
  QString title_;
  QString description_;
  QPixmap logo_;
  int botCount_ = 0;
  int connectedCount_ = 0;
  QString statusText_;
};

namespace {

// Group headings are painted inside the first visible item of each group so
// nav_ keeps exactly one row per page and row numbers remain meaningful.
class NavDelegate : public QStyledItemDelegate {
public:
  enum { GroupRole = Qt::UserRole + 1, CountRole = Qt::UserRole + 2 };

  explicit NavDelegate(QListWidget *list, QObject *parent = nullptr)
      : QStyledItemDelegate(parent), list_(list)
  {
  }

  QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override
  {
    return QSize(0, startsGroup(index) ? 64 : 34);
  }

  void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &index) const override
  {
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    QFont f = o.font;
    QRect r = o.rect;
    if (startsGroup(index)) {
      f.setPixelSize(11);
      f.setWeight(QFont::DemiBold);
      p->setFont(f);
      p->setPen(t.textMuted);
      p->drawText(QRect(r.left() + 10, r.top() + 8, r.width() - 20, 22), Qt::AlignVCenter,
                  index.data(GroupRole).toString());
      r.setTop(r.top() + 32);
    }
    const bool selected = o.state & QStyle::State_Selected;
    if (selected) {
      const QRectF sr = QRectF(r.adjusted(0, 1, 0, -1));
      QWidget *vp = list_ ? list_->viewport() : nullptr;
      if (!backdrop::surface(vp, *p, sr, 8, backdrop::Level::Control)) {
        p->setPen(Qt::NoPen);
        p->setBrush(t.violetSoft);
        p->drawRoundedRect(sr, 8, 8);
      }
    }
    QRect textRect = r.adjusted(10, 0, -10, 0);
    const QIcon icon = index.data(Qt::DecorationRole).value<QIcon>();
    if (!icon.isNull()) {
      const QPixmap pm = icon.pixmap(14, 14);
      const QRect iconRect(textRect.left(), textRect.center().y() - 7, 14, 14);
      p->drawPixmap(iconRect, pm);
      textRect.setLeft(textRect.left() + 22);
    }
    f = uiFont(13, selected ? QFont::DemiBold : QFont::Normal);
    p->setFont(f);
    p->setPen(selected ? t.violetHover : t.textSecondary);
    p->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, index.data().toString());
    if (const int count = index.data(CountRole).toInt(); count > 0) {
      p->setPen(t.violet);
      p->setFont(uiFont(11, QFont::DemiBold));
      p->drawText(r.adjusted(10, 0, -10, 0), Qt::AlignVCenter | Qt::AlignRight,
                  QString::number(count));
    }
    p->restore();
  }

private:
  bool startsGroup(const QModelIndex &index) const
  {
    const int row = index.row();
    const QString group = index.data(GroupRole).toString();
    if (!list_) return true;
    for (int prev = row - 1; prev >= 0; --prev) {
      const QListWidgetItem *item = list_->item(prev);
      if (!item || item->isHidden()) continue;
      return item->data(GroupRole).toString() != group;
    }
    return true;
  }

  QListWidget *list_ = nullptr;
};

class SectionHeader : public QWidget {
public:
  SectionHeader(const QString &title, const QString &subtitle = QString(), QWidget *parent = nullptr)
      : QWidget(parent)
  {
    repaintOnThemeChange(this);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 22, 0, 10);
    layout->setSpacing(2);
    auto *head = roleLabel(title, "section");
    head->setFont(uiFont(14, QFont::DemiBold));
    head->setTextFormat(Qt::PlainText);
    layout->addWidget(head);
    if (!subtitle.isEmpty()) layout->addWidget(mutedLabel(subtitle));
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    if (backdrop::active()) return;
    QPainter p(this);
    p.setPen(QPen(theme().border, 1));
    p.drawLine(0, height() - 1, width(), height() - 1);
  }
};

// A setting row: title + hint on the left, control on the right, an underline
// and a violet bar when the row differs from its saved baseline. Narrow rows
// stack the control under the copy instead of clipping.
class SettingsRow : public QFrame {
public:
  SettingsRow(const QString &title, const QString &hintText, QWidget *control, int pageIndex,
              QWidget *parent = nullptr)
      : QFrame(parent), control_(control)
  {
    setProperty("settingsRow", true);
    setProperty("changed", false);
    setProperty("pageIndex", pageIndex);
    setAttribute(Qt::WA_TranslucentBackground);
    repaintOnThemeChange(this);
    layout_ = new QBoxLayout(QBoxLayout::LeftToRight, this);
    layout_->setContentsMargins(12, 10, 8, 10);
    layout_->setSpacing(24);
    auto *copy = new QVBoxLayout;
    copy->setContentsMargins(0, 0, 0, 0);
    copy->setSpacing(1);
    auto *titleLabel = roleLabel(title, "body");
    titleLabel->setFont(uiFont(13));
    titleLabel->setTextFormat(Qt::PlainText);
    titleLabel->setWordWrap(true);
    copy->addWidget(titleLabel);
    if (!hintText.isEmpty()) {
      auto *hintLabel = mutedLabel(hintText);
      hintLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      hintLabel->setMinimumWidth(0);
      copy->addWidget(hintLabel);
    }
    layout_->addLayout(copy, 1);
    if (control_) {
      control_->setAccessibleName(title);
      layout_->addWidget(control_, 0, Qt::AlignVCenter);
    }
  }

  void setRowChanged(bool changed)
  {
    if (property("changed").toBool() == changed) return;
    setProperty("changed", changed);
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (property("changed").toBool()) {
      p.setPen(Qt::NoPen);
      p.setBrush(theme().violet);
      p.drawRect(QRectF(0, 0, 2, height()));
    }
    if (!backdrop::active()) {
      p.setPen(QPen(theme().border, 1));
      p.drawLine(0, height() - 1, width(), height() - 1);
    }
  }

  void resizeEvent(QResizeEvent *event) override
  {
    QFrame::resizeEvent(event);
    // Stack below 480px, or earlier when the control itself needs most of
    // the row (the four-up theme picker, for example).
    const int required = control_ && control_->minimumWidth() > 0
        ? control_->minimumWidth() + 190
        : 480;
    const bool stack = width() > 0 && width() < qMax(480, required);
    if (stack != stacked_) {
      stacked_ = stack;
      layout_->setSpacing(stack ? 12 : 24);
      layout_->setDirection(stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
      if (control_)
        layout_->setAlignment(control_, stack ? (Qt::AlignLeft | Qt::AlignTop) : Qt::AlignVCenter);
      updateGeometry();
    }
  }

private:
  QBoxLayout *layout_ = nullptr;
  QWidget *control_ = nullptr;
  bool stacked_ = false;
};

} // namespace

// Small segmented control used by the Add server dialog. Unique name so it
// cannot collide with usageoverlay.h's glass SegmentedControl (ODR).
class McpModeSegmentedControl : public QWidget {
public:
  explicit McpModeSegmentedControl(const QStringList &items, QWidget *parent = nullptr) : QWidget(parent)
  {
    setObjectName(QStringLiteral("seg"));
    setAttribute(Qt::WA_StyledBackground);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(0);
    group_ = new QButtonGroup(this);
    for (int i = 0; i < items.size(); ++i) {
      auto *button = new QPushButton(items.at(i), this);
      button->setCheckable(true);
      button->setCursor(Qt::PointingHandCursor);
      group_->addButton(button, i);
      layout->addWidget(button);
      connect(button, &QAbstractButton::clicked, this, [this, i] {
        if (onChanged) onChanged(i);
      });
    }
    if (group_->button(0)) group_->button(0)->setChecked(true);
  }

  int current() const { return group_->checkedId(); }
  std::function<void(int)> onChanged;

private:
  QButtonGroup *group_ = nullptr;
};

QString mcpDiscoverStateLabel(const QString &state, int tools)
{
  if (state == QStringLiteral("add")) return QStringLiteral("Add");
  if (state == QStringLiteral("needs-setup")) return QStringLiteral("Needs setup");
  if (state == QStringLiteral("connecting")) return QStringLiteral("Connecting…");
  if (state == QStringLiteral("needs-sign-in")) return QStringLiteral("Needs sign-in");
  if (state == QStringLiteral("failed")) return QStringLiteral("Failed · Log");
  if (state == QStringLiteral("connected")) {
    if (tools <= 0) return QStringLiteral("Connected");
    return QStringLiteral("Connected · %1 tool%2").arg(tools).arg(tools == 1 ? QString() : QStringLiteral("s"));
  }
  return QStringLiteral("Details");
}

QRect mcpDiscoverCardRect(const QRect &itemRect)
{
  return itemRect.adjusted(0, 0, 0, -8);
}

QRect mcpDiscoverActionRect(const QRect &itemRect)
{
  const QRect card = mcpDiscoverCardRect(itemRect);
  const int width = 136;
  return QRect(card.right() - 12 - width, card.top() + (card.height() - 30) / 2, width, 30);
}

class McpDiscoverModel : public QAbstractListModel {
public:
  enum Role {
    IdRole = Qt::UserRole + 1,
    StateRole,
    ToolCountRole,
    DetailRole,
  };

  explicit McpDiscoverModel(QObject *parent = nullptr) : QAbstractListModel(parent) {}

  int rowCount(const QModelIndex &parent = QModelIndex()) const override
  {
    return parent.isValid() ? 0 : entries_.size();
  }

  QVariant data(const QModelIndex &index, int role) const override
  {
    if (!index.isValid() || index.row() < 0 || index.row() >= entries_.size())
      return QVariant();
    const McpRegistryEntry &entry = entries_.at(index.row());
    const RowState state = states_.value(entry.id);
    switch (role) {
    case Qt::DisplayRole:
    case Qt::AccessibleTextRole:
      return QStringLiteral("%1 — %2").arg(entry.name, mcpDiscoverStateLabel(state.state, state.tools));
    case IdRole:
      return entry.id;
    case StateRole:
      return state.state;
    case ToolCountRole:
      return state.tools;
    case DetailRole:
      return state.detail;
    default:
      return QVariant();
    }
  }

  void setEntries(const QVector<McpRegistryEntry> &entries)
  {
    beginResetModel();
    entries_ = entries;
    endResetModel();
  }

  const QVector<McpRegistryEntry> &entries() const { return entries_; }
  McpRegistryEntry entryAt(int row) const { return entries_.value(row); }

  void setState(const QString &id, const QString &state, int tools, const QString &detail)
  {
    RowState next{state, tools, detail};
    const RowState previous = states_.value(id);
    if (previous.state == next.state && previous.tools == next.tools
        && previous.detail == next.detail)
      return;
    states_.insert(id, next);
    for (int row = 0; row < entries_.size(); ++row) {
      if (entries_.at(row).id != id) continue;
      const QModelIndex idx = index(row, 0);
      emit dataChanged(idx, idx, {StateRole, ToolCountRole, DetailRole, Qt::DisplayRole});
      break;
    }
  }

private:
  struct RowState {
    QString state;
    int tools = 0;
    QString detail;
  };
  QVector<McpRegistryEntry> entries_;
  QHash<QString, RowState> states_;
};

// Brand logo for a registry entry (bundled under :/resources/mcp-logos by the
// catalog's short icon code). Loaded once at up to 128 px so the 28 px tile
// stays crisp on HiDPI screens; unknown codes fall back to the initials tile.
QPixmap mcpLogoPixmap(const QString &iconCode)
{
  static QHash<QString, QPixmap> cache;
  const auto cached = cache.constFind(iconCode);
  if (cached != cache.constEnd()) return cached.value();
  QPixmap pixmap;
  for (const QChar ch : iconCode) {
    if (!ch.isLetterOrNumber()) {
      cache.insert(iconCode, pixmap);
      return pixmap;
    }
  }
  if (iconCode.isEmpty()) return pixmap;
  for (const char *suffix : {".svg", ".png"}) {
    const QString path = QStringLiteral(":/resources/mcp-logos/%1%2")
                             .arg(iconCode, QLatin1String(suffix));
    if (!QFile::exists(path)) continue;
    QImageReader reader(path);
    if (QLatin1String(suffix) == QLatin1String(".svg")) {
      const QSize intrinsic = reader.size();
      if (intrinsic.isValid() && !intrinsic.isEmpty()) {
        const QSize target = intrinsic.scaled(128, 128, Qt::KeepAspectRatio);
        reader.setScaledSize(target);
      }
    }
    QImage image = reader.read();
    if (image.isNull()) {
      image = QImage(path);
      if (!image.isNull() && (image.width() > 128 || image.height() > 128))
        image = image.scaled(128, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    if (!image.isNull()) {
      pixmap = QPixmap::fromImage(image);
      break;
    }
  }
  cache.insert(iconCode, pixmap);
  return pixmap;
}

class McpDiscoverDelegate : public QStyledItemDelegate {
public:
  explicit McpDiscoverDelegate(McpDiscoverModel *model, QObject *parent = nullptr)
      : QStyledItemDelegate(parent), model_(model)
  {
  }

  QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
  {
    return QSize(420, 104);
  }

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override
  {
    if (!model_ || !index.isValid()) return;
    const McpRegistryEntry entry = model_->entryAt(index.row());
    const Theme &t = theme();
    const QRect card = mcpDiscoverCardRect(option.rect);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    const bool hover = option.state & QStyle::State_MouseOver;
    painter->setPen(QPen(t.border, 1));
    painter->setBrush(hover ? t.bgSubtle : t.bgContainer);
    painter->drawRoundedRect(QRectF(card).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);

    const QRect iconRect(card.left() + 12, card.center().y() - 21, 42, 42);
    const QPixmap logo = mcpLogoPixmap(entry.icon);
    if (!logo.isNull()) {
      painter->setPen(QPen(t.dark ? QColor(255, 255, 255, 40) : QColor(0, 0, 0, 22), 1));
      painter->setBrush(QColor(255, 255, 255, 246));
      painter->drawRoundedRect(QRectF(iconRect).adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
      const QRectF logoBounds = QRectF(iconRect).adjusted(7, 7, -7, -7);
      const QSize fitted = logo.size().scaled(logoBounds.size().toSize(), Qt::KeepAspectRatio);
      const QRectF target(logoBounds.center().x() - fitted.width() / 2.0,
                          logoBounds.center().y() - fitted.height() / 2.0,
                          fitted.width(), fitted.height());
      painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
      painter->drawPixmap(target, logo, QRectF(logo.rect()));
    } else {
      painter->setPen(Qt::NoPen);
      painter->setBrush(t.violetSoft);
      painter->drawRoundedRect(QRectF(iconRect), 9, 9);
      painter->setPen(t.violet);
      painter->setFont(uiFont(10, QFont::DemiBold));
      const QString glyph = entry.icon.isEmpty() ? entry.name.left(2).toUpper() : entry.icon.left(3);
      painter->drawText(iconRect, Qt::AlignCenter, glyph);
    }

    const QRect action = mcpDiscoverActionRect(option.rect);
    const int textX = iconRect.right() + 12;
    const int textWidth = qMax(40, action.left() - 12 - textX);
    painter->setFont(uiFont(13, QFont::DemiBold));
    painter->setPen(t.textPrimary);
    painter->drawText(QRect(textX, card.top() + 11, textWidth, 20), Qt::AlignLeft | Qt::AlignVCenter,
                      QFontMetrics(painter->font()).elidedText(entry.name, Qt::ElideRight, textWidth));
    painter->setFont(uiFont(11));
    painter->setPen(t.textMuted);
    const QString meta = entry.vendor.isEmpty()
        ? entry.category
        : QStringLiteral("%1 · %2").arg(entry.vendor, entry.category);
    painter->drawText(QRect(textX, card.top() + 32, textWidth, 16), Qt::AlignLeft | Qt::AlignVCenter,
                      QFontMetrics(painter->font()).elidedText(meta, Qt::ElideRight, textWidth));
    painter->setFont(uiFont(12));
    painter->setPen(t.textSecondary);
    painter->drawText(QRect(textX, card.top() + 52, textWidth, 18), Qt::AlignLeft | Qt::AlignVCenter,
                      QFontMetrics(painter->font()).elidedText(entry.description, Qt::ElideRight,
                                                               textWidth));

    const QString state = index.data(McpDiscoverModel::StateRole).toString();
    const int tools = index.data(McpDiscoverModel::ToolCountRole).toInt();
    QColor fill = t.bgSubtle;
    QColor ink = t.textSecondary;
    QColor edge = t.border;
    if (state == QStringLiteral("add")) {
      fill = t.violet;
      ink = t.violetFg;
      edge = t.violet;
    } else if (state == QStringLiteral("needs-setup")) {
      fill = t.warningSoft;
      ink = t.warning;
      edge = t.warning;
    } else if (state == QStringLiteral("connected")) {
      fill = t.successSoft;
      ink = t.success;
      edge = t.success;
    } else if (state == QStringLiteral("needs-sign-in")) {
      fill = t.violetSoft;
      ink = t.violet;
      edge = t.violet;
    } else if (state == QStringLiteral("failed")) {
      fill = t.dangerSoft;
      ink = t.danger;
      edge = t.danger;
    }
    painter->setPen(QPen(edge, 1));
    painter->setBrush(fill);
    painter->drawRoundedRect(QRectF(action), 8, 8);
    painter->setPen(ink);
    painter->setFont(uiFont(11, QFont::DemiBold));
    const QString label = mcpDiscoverStateLabel(state, tools);
    painter->drawText(action.adjusted(4, 0, -4, 0), Qt::AlignCenter,
                      QFontMetrics(painter->font()).elidedText(label, Qt::ElideRight,
                                                               action.width() - 8));
    painter->restore();
  }

private:
  McpDiscoverModel *model_ = nullptr;
};

namespace {

// Glass dialog with masked password-style fields (master-password reset
// flow). Returns false on cancel; fields' texts land in *values.
bool promptGlassFields(QWidget *parent, const QString &title, const QString &description,
                       const QStringList &placeholders, const QString &acceptLabel,
                       QStringList *values)
{
  auto *dialog = new GlassDialog(parent);
  dialog->setTitle(title);
  dialog->setDescription(description);
  auto *content = new QWidget(dialog);
  auto *layout = new QVBoxLayout(content);
  layout->setContentsMargins(0, 6, 0, 0);
  layout->setSpacing(8);
  QVector<QLineEdit *> edits;
  for (const QString &placeholder : placeholders) {
    auto *edit = new QLineEdit(content);
    edit->setEchoMode(QLineEdit::Password);
    edit->setPlaceholderText(placeholder);
    edit->setFont(uiFont(13));
    layout->addWidget(edit);
    edits.append(edit);
  }
  dialog->setContentWidget(content);
  auto *cancel = new GlassButton(QStringLiteral("Cancel"), dialog);
  auto *accept = new GlassButton(acceptLabel, dialog);
  dialog->setActions({cancel, accept});
  dialog->setControlled(true);
  QObject::connect(dialog, &GlassDialog::openChangeRequested, dialog, &GlassDialog::setOpen);
  bool accepted = false;
  QObject::connect(cancel, &QAbstractButton::clicked, dialog, [dialog] { dialog->setOpen(false); });
  QObject::connect(accept, &QAbstractButton::clicked, dialog, [dialog, &accepted] {
    accepted = true;
    dialog->setOpen(false);
  });
  for (QLineEdit *edit : edits)
    QObject::connect(edit, &QLineEdit::returnPressed, accept, &QAbstractButton::click);
  QEventLoop loop;
  QObject::connect(dialog, &GlassDialog::openChanged, &loop, [&loop](bool open) {
    if (!open) QTimer::singleShot(170, &loop, &QEventLoop::quit);
  });
  QObject::connect(dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
  dialog->setOpen(true);
  if (!edits.isEmpty()) edits.first()->setFocus();
  loop.exec();
  if (accepted) {
    values->clear();
    for (const QLineEdit *edit : edits) values->append(edit->text());
  }
  dialog->deleteLater();
  return accepted;
}

bool confirmMcpCommandLaunch(QWidget *parent, const QString &entryName, const QString &command)
{
  auto *dialog = new GlassDialog(parent);
  dialog->setControlled(true);
  dialog->setTitle(QStringLiteral("Run %1?").arg(entryName));
  dialog->setDescription(QStringLiteral("LazyCode will start this local MCP server command. "
                                        "Only continue if you trust this server."));
  auto *content = new QWidget(dialog);
  auto *layout = new QVBoxLayout(content);
  layout->setContentsMargins(0, 6, 0, 0);
  layout->setSpacing(8);
  auto *commandLabel = new QLabel(command, content);
  commandLabel->setFont(codeFont(11));
  commandLabel->setTextFormat(Qt::PlainText);
  commandLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  commandLabel->setWordWrap(true);
  commandLabel->setStyleSheet(QStringLiteral("padding:8px;"));
  layout->addWidget(commandLabel);
  layout->addWidget(mutedLabel(QStringLiteral("This command is shown once before the server's "
                                              "first launch.")));
  dialog->setContentWidget(content);
  auto *cancel = new GlassButton(QStringLiteral("Cancel"), dialog);
  auto *run = new GlassButton(QStringLiteral("Run and add"), dialog);
  run->setObjectName(QStringLiteral("mcpCommandConfirm"));
  dialog->setActions({cancel, run});
  QObject::connect(dialog, &GlassDialog::openChangeRequested, dialog, &GlassDialog::setOpen);
  auto accepted = std::make_shared<bool>(false);
  QObject::connect(cancel, &QAbstractButton::clicked, dialog, [dialog] { dialog->setOpen(false); });
  QObject::connect(run, &QAbstractButton::clicked, dialog, [dialog, accepted] {
    *accepted = true;
    dialog->setOpen(false);
  });
  QEventLoop loop;
  QObject::connect(dialog, &GlassDialog::openChanged, &loop, [&loop](bool open) {
    if (!open) QTimer::singleShot(170, &loop, &QEventLoop::quit);
  });
  QObject::connect(dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
  dialog->setOpen(true);
  loop.exec();
  dialog->deleteLater();
  return *accepted;
}

QPalette paletteWithColor(const QColor &color)
{
  QPalette palette;
  palette.setColor(QPalette::Window, color);
  palette.setColor(QPalette::Base, color);
  return palette;
}

// .secret-row: bordered container box, radius 7.
class SecretRowBox : public QWidget {
public:
  explicit SecretRowBox(QWidget *parent = nullptr) : QWidget(parent) { repaintOnThemeChange(this); }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, painter, bounds, 7, backdrop::Level::Card)) {
      painter.setPen(QPen(t.border, 1));
      painter.setBrush(t.bgContainer);
      painter.drawRoundedRect(bounds, 7, 7);
    }
  }
};

class ChipBox : public QWidget {
public:
  ChipBox(const QColor &bg, int radius, QWidget *parent = nullptr) : QWidget(parent), bg_(bg), radius_(radius)
  {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5),
                          radius_, backdrop::Level::Control))
      return;
    painter.setPen(Qt::NoPen);
    painter.setBrush(bg_);
    painter.drawRoundedRect(rect(), radius_, radius_);
  }

private:
  QColor bg_;
  int radius_ = 5;
};

class FlowLayout : public QLayout {
public:
  explicit FlowLayout(QWidget *parent = nullptr, int margin = 0, int hSpacing = 5, int vSpacing = 5)
      : QLayout(parent), hSpacing_(hSpacing), vSpacing_(vSpacing)
  {
    setContentsMargins(margin, margin, margin, margin);
  }
  ~FlowLayout() override
  {
    QLayoutItem *item;
    while ((item = takeAt(0))) delete item;
  }
  void addItem(QLayoutItem *item) override { items_.append(item); }
  int count() const override { return items_.size(); }
  QLayoutItem *itemAt(int index) const override { return items_.value(index); }
  QLayoutItem *takeAt(int index) override
  {
    if (index < 0 || index >= items_.size()) return nullptr;
    return items_.takeAt(index);
  }
  Qt::Orientations expandingDirections() const override { return {}; }
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int width) const override
  {
    const QMargins m = contentsMargins();
    const int available = qMax(1, width - m.left() - m.right());
    int y = m.top();
    int lineHeight = 0;
    int x = 0;
    lineHeight = 0;
    for (const QLayoutItem *item : items_) {
      if (item->isEmpty()) continue;
      const QSize size = item->sizeHint();
      if (x > 0 && x + size.width() > available) {
        y += lineHeight + vSpacing_;
        x = 0;
        lineHeight = 0;
      }
      x += size.width() + hSpacing_;
      lineHeight = qMax(lineHeight, size.height());
    }
    return y + lineHeight + m.bottom();
  }
  void setGeometry(const QRect &rect) override
  {
    QLayout::setGeometry(rect);
    const QMargins m = contentsMargins();
    const int available = qMax(1, rect.width() - m.left() - m.right());
    int x = m.left();
    int y = m.top();
    int lineHeight = 0;
    for (QLayoutItem *item : items_) {
      if (item->isEmpty()) continue;
      const QSize size = item->sizeHint();
      if (x > m.left() && x + size.width() > m.left() + available) {
        x = m.left();
        y += lineHeight + vSpacing_;
        lineHeight = 0;
      }
      item->setGeometry(QRect(QPoint(rect.x() + x, rect.y() + y), size));
      x += size.width() + hSpacing_;
      lineHeight = qMax(lineHeight, size.height());
    }
  }
  QSize sizeHint() const override
  {
    if (items_.isEmpty()) return QSize();
    int maxWidth = 0;
    int x = 0;
    int lineHeight = 0;
    for (const QLayoutItem *item : items_) {
      if (item->isEmpty()) continue;
      const QSize size = item->sizeHint();
      if (x > 0 && x + size.width() > 520) {
        maxWidth = qMax(maxWidth, x - hSpacing_);
        x = 0;
        lineHeight = 0;
      }
      x += size.width() + hSpacing_;
      lineHeight = qMax(lineHeight, size.height());
    }
    maxWidth = qMax(maxWidth, qMax(0, x - hSpacing_));
    const QMargins m = contentsMargins();
    return QSize(maxWidth + m.left() + m.right(), lineHeight + m.top() + m.bottom());
  }

private:
  QList<QLayoutItem *> items_;
  int hSpacing_ = 5;
  int vSpacing_ = 5;
};

class ChipButton : public QAbstractButton {
public:
  explicit ChipButton(const QString &text, QWidget *parent = nullptr) : QAbstractButton(parent), text_(text)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

  QSize sizeHint() const override
  {
    return QSize(QFontMetrics(uiFont(10)).horizontalAdvance(text_) + 16, 22);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, painter, bounds, 11, backdrop::Level::Control)) {
      painter.setPen(QPen(underMouse() ? t.violet : t.border, 1));
      painter.setBrush(underMouse() ? t.violetSoft : t.bgSubtle);
      painter.drawRoundedRect(bounds, 11, 11);
    }
    painter.setFont(uiFont(10));
    painter.setPen(underMouse() ? t.violetHover : t.textSecondary);
    painter.drawText(rect(), Qt::AlignCenter, text_);
  }

private:
  QString text_;
};

class EngineCardButton : public QAbstractButton {
public:
  EngineCardButton(const QString &iconName, const QString &title, const QString &desc, QWidget *parent = nullptr)
      : QAbstractButton(parent)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    repaintOnThemeChange(this);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(9);
    auto *icon = new QLabel(this);
    icon->setPixmap(iconPixmap(iconName, 15, theme().textTertiary, devicePixelRatioF()));
    icon->setFixedSize(15, 15);
    layout->addWidget(icon, 0, Qt::AlignTop);
    auto *copy = new QWidget(this);
    auto *copyLayout = new QVBoxLayout(copy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(1);
    auto *strong = new QLabel(title, copy);
    strong->setFont(uiFont(12, QFont::DemiBold));
    strong->setProperty("role", QStringLiteral("body"));
    strong->setTextFormat(Qt::PlainText);
    auto *small = new QLabel(desc, copy);
    small->setFont(uiFont(11));
    small->setProperty("role", QStringLiteral("muted"));
    small->setWordWrap(true);
    small->setTextFormat(Qt::PlainText);
    copyLayout->addWidget(strong);
    copyLayout->addWidget(small);
    layout->addWidget(copy, 1);
  }

  bool cardActive = false;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (backdrop::surface(this, painter, bounds, 9, backdrop::Level::Card)) {
      if (cardActive) {
        painter.setPen(QPen(t.alpha(t.violet, 0.75), 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(bounds, 9, 9);
      }
    } else {
      painter.setPen(QPen(cardActive ? t.alpha(t.violet, 0.65) : t.border, 1));
      painter.setBrush(cardActive ? t.violetSoft : (underMouse() ? t.bgHover : QColor(Qt::transparent)));
      painter.drawRoundedRect(bounds, 9, 9);
    }
  }
};

class PermissionPresetCard : public QAbstractButton {
public:
  explicit PermissionPresetCard(PermissionPreset preset, QWidget *parent = nullptr)
      : QAbstractButton(parent), preset_(preset)
  {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setMinimumHeight(76);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
    connect(this, &QAbstractButton::toggled, this, [this](bool) { update(); });
  }

  PermissionPreset preset() const { return preset_; }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool active = isChecked();
    const bool risk = preset_ == PermissionPreset::FullAccess;
    const QColor accent = risk ? t.danger : t.violet;
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (backdrop::surface(this, painter, bounds, 9, backdrop::Level::Card)) {
      if (active) {
        painter.setPen(QPen(t.alpha(accent, 0.75), 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(bounds, 9, 9);
      }
    } else {
      painter.setPen(QPen(active ? t.alpha(accent, 0.65) : t.border, 1));
      painter.setBrush(active ? (risk ? t.dangerSoft : t.violetSoft)
                              : (underMouse() ? t.bgHover : QColor(Qt::transparent)));
      painter.drawRoundedRect(bounds, 9, 9);
    }

    const QRectF chip(12, (height() - 28) / 2.0, 28, 28);
    if (!backdrop::surface(this, painter, chip, 7, backdrop::Level::Control)) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(risk ? t.alpha(t.danger, 0.16) : t.bgMuted);
      painter.drawRoundedRect(chip, 7, 7);
    }
    const QString icon = preset_ == PermissionPreset::ReadOnly
        ? QStringLiteral("eye")
        : preset_ == PermissionPreset::WorkspaceWrite ? QStringLiteral("edit")
                                                      : QStringLiteral("alert");
    paintIcon(painter, icon, chip.adjusted(7, 7, -7, -7),
              risk ? t.danger : (active ? accent : t.textSecondary));

    const qreal textX = chip.right() + 12;
    painter.setFont(uiFont(12, QFont::DemiBold));
    painter.setPen(t.textPrimary);
    painter.drawText(QRectF(textX, 10, width() - textX - 42, 18),
                     Qt::AlignVCenter | Qt::AlignLeft, presetLabel(preset_));
    painter.setFont(uiFont(10));
    painter.setPen(t.textTertiary);
    painter.drawText(QRectF(textX, 29, width() - textX - 42, height() - 34),
                     Qt::TextWordWrap | Qt::AlignTop | Qt::AlignLeft,
                     presetDescription(preset_));

    const QRectF ring(width() - 30, height() / 2.0 - 8, 16, 16);
    painter.setPen(QPen(active ? accent : t.borderStrong, 1.2));
    painter.setBrush(active ? accent : QBrush(Qt::NoBrush));
    painter.drawEllipse(ring);
    if (active) {
      painter.setPen(QPen(risk ? QColor(255, 255, 255) : t.violetFg, 1.6, Qt::SolidLine,
                          Qt::RoundCap, Qt::RoundJoin));
      painter.setBrush(Qt::NoBrush);
      QPainterPath tick;
      tick.moveTo(ring.left() + 4.2, ring.center().y() + 0.2);
      tick.lineTo(ring.center().x() - 0.6, ring.bottom() - 4.2);
      tick.lineTo(ring.right() - 3.8, ring.top() + 4.2);
      painter.drawPath(tick);
    }
  }

private:
  PermissionPreset preset_;
};

void styleField(QWidget *widget)
{
  if (!widget) return;
  QPalette palette = widget->palette();
  const QColor base = backdrop::active() ? QColor(Qt::transparent) : theme().bgSubtle;
  palette.setColor(QPalette::Base, base);
  palette.setColor(QPalette::Text, theme().textPrimary);
  palette.setColor(QPalette::Button, base);
  palette.setColor(QPalette::ButtonText, theme().textPrimary);
  palette.setColor(QPalette::WindowText, theme().textPrimary);
  widget->setPalette(palette);
}

QWidget *pageShell(QVBoxLayout **layoutOut)
{
  auto *page = new QWidget;
  auto *layout = new QVBoxLayout(page);
  layout->setContentsMargins(0, 0, 0, 24);
  layout->setSpacing(0);
  *layoutOut = layout;
  return page;
}

class ThemeCard : public QAbstractButton {
public:
  ThemeCard(const QString &id, const QString &name, const QString &hint, const QColor &bg,
            const QColor &accent, const QColor &surface, QWidget *parent = nullptr)
      : QAbstractButton(parent), id_(id), name_(name), hint_(hint), bg_(bg), accent_(accent),
        surface_(surface)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setMinimumHeight(68);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
  }
  QString id() const { return id_; }
  void setChosen(bool chosen) { chosen_ = chosen; update(); }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (backdrop::surface(this, painter, bounds, 8, backdrop::Level::Card)) {
      if (chosen_) {
        painter.setPen(QPen(t.violet, 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(bounds, 8, 8);
      }
    } else {
      painter.setPen(QPen(chosen_ ? t.violet : (underMouse() ? t.borderStrong : t.border), 1));
      painter.setBrush(chosen_ ? t.violetSoft : t.bgContainer);
      painter.drawRoundedRect(bounds, 8, 8);
    }
    const QRectF swatch(6, 6, width() - 12, 28);
    QPainterPath clip;
    clip.addRoundedRect(swatch, 4, 4);
    painter.save();
    painter.setClipPath(clip);
    painter.fillRect(QRectF(swatch.left(), swatch.top(), swatch.width() * 0.62, swatch.height()), accent_);
    painter.fillRect(QRectF(swatch.left() + swatch.width() * 0.62, swatch.top(),
                            swatch.width() * 0.38, swatch.height()), bg_);
    painter.fillRect(QRectF(swatch.left(), swatch.bottom() - 5, swatch.width(), 5), surface_);
    painter.restore();
    painter.setFont(uiFont(11, QFont::DemiBold));
    painter.setPen(t.textPrimary);
    painter.drawText(QRectF(8, 36, width() - 16, 14), Qt::AlignVCenter | Qt::AlignLeft, name_);
    painter.setFont(uiFont(10));
    painter.setPen(t.textTertiary);
    painter.drawText(QRectF(8, 50, width() - 16, 12), Qt::AlignVCenter | Qt::AlignLeft,
                     QFontMetrics(uiFont(10)).elidedText(hint_, Qt::ElideRight, width() - 18));
  }

private:
  QString id_;
  QString name_;
  QString hint_;
  QColor bg_;
  QColor accent_;
  QColor surface_;
  bool chosen_ = false;
};

} // namespace

class ThemePicker : public QWidget {
public:
  explicit ThemePicker(const QString &current, QWidget *parent = nullptr) : QWidget(parent)
  {
    struct Entry { QString id; QString name; QString hint; QColor bg; QColor accent; QColor surface; };
    const QColor customAccent = backdrop::active() ? backdrop::accent() : theme().violet;
    const QVector<Entry> entries{
        {QStringLiteral("charcoal-dark"), QStringLiteral("Charcoal dark"), QStringLiteral("Charcoal & amber"), QColor(QStringLiteral("#161616")), QColor(QStringLiteral("#fcc773")), QColor(QStringLiteral("#2b2b2b"))},
        {QStringLiteral("charcoal-light"), QStringLiteral("Charcoal light"), QStringLiteral("White & amber"), QColor(QStringLiteral("#f8f8f8")), QColor(QStringLiteral("#fcc773")), QColor(QStringLiteral("#f0f0f0"))},
        {QStringLiteral("custom"), QStringLiteral("Custom"), QStringLiteral("Wallpaper & glass"), QColor(QStringLiteral("#141214")), customAccent, QColor(QStringLiteral("#2a262c"))},
    };
    chosen_ = current == QStringLiteral("custom") ? QStringLiteral("custom") : Theme::migrateName(current);
    auto *grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(7);
    int index = 0;
    for (const Entry &entry : entries) {
      auto *card = new ThemeCard(entry.id, entry.name, entry.hint, entry.bg,
                                 entry.accent, entry.surface, this);
      card->setChosen(entry.id == chosen_);
      connect(card, &QAbstractButton::clicked, this, [this, id = entry.id] { choose(id); });
      grid->addWidget(card, 0, index);
      cards_.append(card);
      ++index;
    }
  }

  void setChosenId(const QString &id)
  {
    chosen_ = id;
    for (ThemeCard *card : cards_) card->setChosen(card->id() == chosen_);
  }

  QString current() const { return chosen_; }
  std::function<void(const QString &)> onChanged;

private:
  void choose(const QString &id)
  {
    chosen_ = id;
    for (ThemeCard *card : cards_) card->setChosen(card->id() == chosen_);
    if (onChanged) onChanged(chosen_);
  }

  QVector<ThemeCard *> cards_;
  QString chosen_;
};

// Home background preview: cover-cropped artwork under the same dark scrim
// used on the Home canvas, or a built-in placeholder when none is selected.
class BackgroundPreview : public QWidget {
public:
  explicit BackgroundPreview(QWidget *parent = nullptr) : QWidget(parent)
  {
    repaintOnThemeChange(this);
    setFixedSize(360, 168);
    setAccessibleName(QStringLiteral("Home background preview"));
  }

  void setPreview(const QString &path, int dim, int blur = 60)
  {
    const int b = qBound(0, blur, 100);
    if (path == path_ && qBound(0, dim, 100) == requestedDim_ && b == blur_ && !cached_.isNull()) return;
    path_ = path;
    image_ = path.isEmpty() ? QImage() : QImage(path);
    custom_ = !image_.isNull();
    requestedDim_ = qBound(0, dim, 100);
    // Preview what the window will do: a bright image gets the same
    // legibility floor as the real backdrop.
    dim_ = qMax(requestedDim_, custom_ ? backdrop::dimFloorFor(image_) : 0);
    blur_ = b;
    cached_ = QPixmap();
    update();
  }

  // Darkness the preview actually paints (slider value, or the floor).
  int effectiveDim() const { return dim_; }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath clip;
    clip.addRoundedRect(bounds, 10, 10);
    p.save();
    p.setClipPath(clip);
    if (custom_) {
      p.setRenderHint(QPainter::SmoothPixmapTransform, true);
      const QSize box = bounds.size().toSize();
      if (cached_.isNull() || cachedSize_ != box) {
        cachedSize_ = box;
        const QImage scaled = image_.scaled(box, Qt::KeepAspectRatioByExpanding,
                                            Qt::SmoothTransformation);
        const QImage crop = scaled.copy(qMax(0, (scaled.width() - box.width()) / 2),
                                        qMax(0, (scaled.height() - box.height()) / 2),
                                        qMin(box.width(), scaled.width()),
                                        qMin(box.height(), scaled.height()));
        cached_ = blur_ > 0
            ? glass::blurPixmap(
                  QPixmap::fromImage(crop.scaled(qMax(1, box.width() / 4),
                                                 qMax(1, box.height() / 4),
                                                 Qt::IgnoreAspectRatio,
                                                 Qt::SmoothTransformation)),
                  backdrop::blurRadius(blur_))
                  .scaled(box, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            : QPixmap::fromImage(crop);
      }
      p.drawPixmap(bounds.toRect(), cached_);
      p.fillRect(bounds, QColor(12, 9, 8, qRound(dim_ / 100.0 * 255)));
      // A tiny translucent prompt bar hints at the focused Home layout.
      const QRectF bar(bounds.center().x() - 104, bounds.center().y() - 15, 208, 30);
      p.setPen(QPen(QColor(255, 255, 255, 26), 1));
      p.setBrush(QColor(18, 16, 18, 60));
      p.drawRoundedRect(bar, 8, 8);
      p.setFont(uiFont(10));
      p.setPen(QColor(255, 255, 255, 180));
      p.drawText(bar.adjusted(12, 0, -12, 0), Qt::AlignVCenter | Qt::AlignLeft,
                 QStringLiteral("Prompt away…"));
    } else {
      QLinearGradient fallback(bounds.topLeft(), bounds.bottomRight());
      fallback.setColorAt(0.0, t.bgMuted);
      fallback.setColorAt(1.0, t.bgSubtle);
      p.fillRect(bounds, fallback);
      p.setFont(uiFont(11, QFont::DemiBold));
      p.setPen(t.textSecondary);
      p.drawText(bounds.adjusted(12, 0, -12, 0), Qt::AlignCenter,
                 QStringLiteral("Built-in LazyCode background"));
    }
    p.restore();
    if (!backdrop::active()) {
      p.setPen(QPen(t.border, 1));
      p.setBrush(Qt::NoBrush);
      p.drawRoundedRect(bounds, 10, 10);
    }
  }

private:
  QString path_;
  QImage image_;
  QPixmap cached_;
  QSize cachedSize_;
  int requestedDim_ = 45;
  int dim_ = 45;
  int blur_ = 60;
  bool custom_ = false;
};

SettingsDialog::SettingsDialog(AppSettings *settings, const QString &apiKey, QWidget *parent,
                               const QString &workspaceRoot, service::ServiceClient *service,
                               ModelCatalog *modelCatalog)
    : QWidget(parent), draft_(*settings), apiKey_(apiKey), workspaceRoot_(workspaceRoot),
      service_(service), modelCatalog_(modelCatalog)
{
  setFocusPolicy(Qt::StrongFocus);
  setAttribute(Qt::WA_StyledBackground, false);
  repaintOnThemeChange(this);

  card_ = new QWidget(this);
  card_->setAutoFillBackground(false);
  auto *outer = new QVBoxLayout(card_);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  auto *head = new QWidget(card_);
  head->setFixedHeight(kHeaderHeight);
  auto *headLayout = new QHBoxLayout(head);
  headLayout->setContentsMargins(20, 13, 10, 10);
  auto *headCopy = new QWidget(head);
  auto *headCopyLayout = new QVBoxLayout(headCopy);
  headCopyLayout->setContentsMargins(0, 0, 0, 0);
  headCopyLayout->setSpacing(2);
  auto *title = new QLabel(QStringLiteral("Settings"), headCopy);
  title->setFont(hig::font(hig::TextStyle::Headline));
  headCopyLayout->addWidget(title);
  auto *subtitle = new QLabel(
      QStringLiteral("Everything runs locally. Only your configured model endpoint receives prompts."),
      headCopy);
  subtitle->setFont(hig::font(hig::TextStyle::Subheadline));
  subtitle->setProperty("role", QStringLiteral("muted"));
  headCopyLayout->addWidget(subtitle);
  headLayout->addWidget(headCopy, 1);
  auto *close = new IconButton(QStringLiteral("close"), 13, head);
  close->setFixedSize(24, 24);
  connect(close, &QAbstractButton::clicked, this, [this] { requestClose(); });
  headLayout->addWidget(close, 0, Qt::AlignTop);
  outer->addWidget(head);

  auto *body = new QWidget(card_);
  auto *bodyLayout = new QHBoxLayout(body);
  bodyLayout->setContentsMargins(0, 0, 0, 0);
  bodyLayout->setSpacing(0);

  auto *navColumn = new QWidget(body);
  navColumn->setFixedWidth(kNavWidth);
  auto *navColumnLayout = new QVBoxLayout(navColumn);
  navColumnLayout->setContentsMargins(10, 16, 10, 10);
  navColumnLayout->setSpacing(8);
  search_ = new QLineEdit(navColumn);
  search_->setPlaceholderText(QStringLiteral("Search settings…"));
  search_->setClearButtonEnabled(true);
  search_->setFont(hig::font(hig::TextStyle::Subheadline));
  search_->setFixedHeight(34);
  applySearchFieldStyle(search_);
  search_->installEventFilter(this);
  navColumnLayout->addWidget(search_);
  searchEmpty_ = new QLabel(QStringLiteral("No matching settings"), navColumn);
  searchEmpty_->setFont(uiFont(11));
  searchEmpty_->setWordWrap(true);
  searchEmpty_->setProperty("role", QStringLiteral("muted"));
  searchEmpty_->hide();
  navColumnLayout->addWidget(searchEmpty_);
  nav_ = new QListWidget(navColumn);
  nav_->setObjectName(QStringLiteral("settingsNav"));
  nav_->setCursor(Qt::PointingHandCursor);
  nav_->viewport()->setCursor(Qt::PointingHandCursor);
  nav_->setFrameShape(QFrame::NoFrame);
  nav_->setFont(uiFont(13));
  nav_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  nav_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  nav_->viewport()->setAutoFillBackground(false);
  nav_->setPalette(paletteWithColor(Qt::transparent));
  nav_->setItemDelegate(new NavDelegate(nav_, nav_));
  const auto tabs = QVector<QPair<QString, QString>>{
      {QStringLiteral("sliders"), QStringLiteral("General")},
      {QStringLiteral("image"), QStringLiteral("Appearance")},
      {QStringLiteral("cpu"), QStringLiteral("Models & provider")},
      {QStringLiteral("bot"), QStringLiteral("Agents")},
      {QStringLiteral("plug"), QStringLiteral("MCP servers")},
      {QStringLiteral("shield"), QStringLiteral("Permissions")},
      {QStringLiteral("send"), QStringLiteral("Remote")},
      {QStringLiteral("lock"), QStringLiteral("Secrets")},
      {QStringLiteral("user"), QStringLiteral("Account")},
      {QStringLiteral("info"), QStringLiteral("About")},
      {QStringLiteral("sparkles"), QStringLiteral("Skills")},
      {QStringLiteral("brain"), QStringLiteral("Memory")},
      {QStringLiteral("message"), QStringLiteral("Integrations")},
  };
  const QStringList groups{
      QStringLiteral("App"),   QStringLiteral("App"),   QStringLiteral("Agent"),
      QStringLiteral("Agent"), QStringLiteral("Agent"), QStringLiteral("Security"),
      QStringLiteral("Security"), QStringLiteral("Security"), QStringLiteral("Security"),
      QStringLiteral("Account"), QStringLiteral("Account"),
      QStringLiteral("Agent"), QStringLiteral("Agent"),
      QStringLiteral("Agent"),
  };
  for (int i = 0; i < tabs.size(); ++i) {
    auto *item = new QListWidgetItem(QIcon(iconPixmap(tabs.at(i).first, 14, theme().textTertiary)),
                                     tabs.at(i).second, nav_);
    item->setData(NavDelegate::GroupRole, groups.value(i));
    item->setData(NavDelegate::CountRole, 0);
  }
  navColumnLayout->addWidget(nav_, 1);
  bodyLayout->addWidget(navColumn);

  stack_ = new QStackedWidget(body);
  const auto addPage = [this](QWidget *page) {
    auto *scroll = new QScrollArea(stack_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
    scroll->viewport()->setAutoFillBackground(false);
    scroll->setPalette(paletteWithColor(Qt::transparent));
    auto *host = new QWidget(scroll);
    host->setAutoFillBackground(false);
    auto *center = new QHBoxLayout(host);
    center->setContentsMargins(32, 28, 32, 28);
    center->setSpacing(0);
    auto *inner = new QWidget(host);
    inner->setMaximumWidth(kColumnMax);
    auto *innerLayout = new QVBoxLayout(inner);
    innerLayout->setContentsMargins(0, 0, 0, 0);
    innerLayout->setSpacing(0);
    page->setParent(inner);
    innerLayout->addWidget(page);
    center->addStretch(1);
    center->addWidget(inner, 100);
    center->addStretch(1);
    scroll->setWidget(host);
    // QScrollArea::setWidget() turns autoFillBackground on for the host; turn
    // it back off so the flat wallpaper/glass behind the dialog shows through.
    host->setAutoFillBackground(false);
    host->setPalette(paletteWithColor(Qt::transparent));
    scroll->viewport()->setAutoFillBackground(false);
    scroll->viewport()->setPalette(paletteWithColor(Qt::transparent));
    stack_->addWidget(scroll);
  };
  addPage(buildGeneralPage());
  addPage(buildAppearancePage());
  addPage(buildModelsPage());
  addPage(buildAgentsPage());
  addPage(buildMcpPage());
  addPage(buildPermissionsPage());
  addPage(buildRemotePage());
  addPage(buildSecretsPage());
  addPage(buildAccountPage());
  addPage(buildAboutPage());
  addPage(buildSkillsPage());
  addPage(buildMemoryPage());
  addPage(buildIntegrationsPage());
  bodyLayout->addWidget(stack_, 1);
  connect(nav_, &QListWidget::currentRowChanged, stack_, &QStackedWidget::setCurrentIndex);
  connect(nav_, &QListWidget::currentRowChanged, this, [this](int row) {
    if (row == 12) refreshIntegrationsStatus();
  });
  nav_->setCurrentRow(0);
  outer->addWidget(body, 1);

  indexPageKeywords();
  connect(search_, &QLineEdit::textChanged, this, [this](const QString &query) { filterNav(query); });
  const auto addShortcut = [this](const QKeySequence &sequence, const std::function<void()> &handler) {
    auto *shortcut = new QShortcut(sequence, this);
    shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(shortcut, &QShortcut::activated, this, handler);
  };
  addShortcut(QKeySequence::Find, [this] {
    if (!search_) return;
    search_->setFocus();
    search_->selectAll();
  });
  addShortcut(QKeySequence(Qt::CTRL | Qt::Key_Tab), [this] { cycleTab(1); });
  addShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), [this] { cycleTab(-1); });
  addShortcut(QKeySequence::Save, [this] {
    if (saveButton_ && saveButton_->isEnabled()) emit saved();
  });

  auto *footer = new QWidget(card_);
  footer->setFixedHeight(kFooterHeight);
  auto *footerLayout = new QHBoxLayout(footer);
  footerLayout->setContentsMargins(32, 8, 32, 8);
  footerLayout->setSpacing(8);
  dirtyLabel_ = new QLabel(QStringLiteral("All changes saved"), footer);
  dirtyLabel_->setProperty("role", QStringLiteral("muted"));
  dirtyLabel_->setFont(uiFont(12));
  footerLayout->addWidget(dirtyLabel_);
  footerLayout->addStretch(1);
  auto *cancel = new QPushButton(QStringLiteral("Cancel"), footer);
  cancel->setAutoDefault(false);
  connect(cancel, &QPushButton::clicked, this, [this] { requestClose(); });
  footerLayout->addWidget(cancel);
  saveButton_ = new QPushButton(QStringLiteral("Save changes"), footer);
  saveButton_->setProperty("role", QStringLiteral("primary"));
  saveButton_->setDefault(true);
  connect(saveButton_, &QPushButton::clicked, this, [this] { emit saved(); });
  footerLayout->addWidget(saveButton_);
  outer->addWidget(footer);

  const auto watch = [this](QObject *object) {
    if (object->property("mcpListSwitch").toBool()
        || object->property("ignoreDirty").toBool()) return;
    if (auto *edit = qobject_cast<QLineEdit *>(object)) {
      if (edit == search_ || edit == secretNameEdit_ || edit == secretValueEdit_) return;
      connect(edit, &QLineEdit::textChanged, this, [this] { updateDirtyState(); });
    } else if (auto *combo = qobject_cast<QComboBox *>(object)) {
      connect(combo, &QComboBox::currentIndexChanged, this, [this] { updateDirtyState(); });
    } else if (auto *slider = qobject_cast<QSlider *>(object)) {
      connect(slider, &QSlider::valueChanged, this, [this] { updateDirtyState(); });
    } else if (auto *spin = qobject_cast<QSpinBox *>(object)) {
      connect(spin, &QSpinBox::valueChanged, this, [this] { updateDirtyState(); });
    } else if (auto *dspin = qobject_cast<QDoubleSpinBox *>(object)) {
      connect(dspin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
              [this](double) { updateDirtyState(); });
    } else if (auto *plain = qobject_cast<QPlainTextEdit *>(object)) {
      if (plain == roleEditor_) return;
      connect(plain, &QPlainTextEdit::textChanged, this, [this] { updateDirtyState(); });
    } else if (auto *text = qobject_cast<QTextEdit *>(object)) {
      connect(text, &QTextEdit::textChanged, this, [this] { updateDirtyState(); });
    } else if (auto *button = qobject_cast<QAbstractButton *>(object)) {
      if (!button->isCheckable()) return;
      connect(button, &QAbstractButton::toggled, this, [this] { updateDirtyState(); });
    }
  };
  for (QObject *object : findChildren<QObject *>()) watch(object);

  applyDialogStyle();
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
    applyDialogStyle();
  });

  baseline_ = snapshotValues();
  baselineSpecial_ = specialState();
  updateDirtyState();
}

void SettingsDialog::applyDialogStyle()
{
  setStyleSheet(buildSettingsStyle(theme()));
  if (testResultLabel_) {
    const bool ok = testResultLabel_->property("ok").toBool();
    QPalette palette = testResultLabel_->palette();
    palette.setColor(QPalette::WindowText, ok ? theme().success : theme().danger);
    palette.setColor(QPalette::Window, ok ? theme().successSoft : theme().dangerSoft);
    palette.setColor(QPalette::Base, ok ? theme().successSoft : theme().dangerSoft);
    testResultLabel_->setPalette(palette);
  }
  if (nav_) nav_->viewport()->update();
  update();
}

QRectF SettingsDialog::cardRect() const
{
  const qreal width = qMin<qreal>(1000, this->width() - 60);
  const qreal height = qMin<qreal>(760, this->height() - 60);
  return QRectF((this->width() - width) / 2.0, (this->height() - height) / 2.0, width, height);
}

void SettingsDialog::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  if (card_) card_->setGeometry(cardRect().toRect());
}

void SettingsDialog::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  fadeIn(this, 220); // modal-in
}

void SettingsDialog::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  painter.fillRect(rect(), QColor(0, 0, 0, 102));
  const QRectF card = cardRect();
  const bool frosted = backdrop::surface(this, painter, card, 12, backdrop::Level::Popup);
  if (!frosted) {
    painter.setPen(QPen(t.border, 1));
    painter.setBrush(t.dark ? t.bgElevated : t.bgLayout);
    painter.drawRoundedRect(card, 12, 12);
  }

  if (!frosted) {
    painter.setPen(QPen(t.borderTertiary, 1));
    painter.drawLine(QPointF(card.left(), card.top() + kHeaderHeight),
                     QPointF(card.right(), card.top() + kHeaderHeight));
    painter.drawLine(QPointF(card.left(), card.bottom() - kFooterHeight),
                     QPointF(card.right(), card.bottom() - kFooterHeight));
    painter.drawLine(QPointF(card.left() + kNavWidth, card.top() + kHeaderHeight),
                     QPointF(card.left() + kNavWidth, card.bottom() - kFooterHeight));
    QColor panelTint = t.bgSubtle;
    panelTint.setAlpha(t.dark ? 110 : 180);
    painter.fillRect(QRectF(card.left() + 1, card.top() + kHeaderHeight + 1, kNavWidth - 1,
                            card.height() - kHeaderHeight - kFooterHeight - 2),
                     panelTint);
    painter.fillRect(QRectF(card.left() + 1, card.bottom() - kFooterHeight + 1,
                            card.width() - 2, kFooterHeight - 2),
                     panelTint);
  }
}

void SettingsDialog::mousePressEvent(QMouseEvent *event)
{
  if (!cardRect().contains(event->position())) {
    requestClose();
    return;
  }
  QWidget::mousePressEvent(event);
}

void SettingsDialog::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_Escape) {
    requestClose();
    return;
  }
  QWidget::keyPressEvent(event);
}

// Search box: Down/Return hand focus to the section list.
bool SettingsDialog::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == search_ && event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
      if (nav_) nav_->setFocus();
      return true;
    }
  }
  if (mcpDiscoverList_ && watched == mcpDiscoverList_->viewport()
      && (event->type() == QEvent::MouseButtonRelease
          || event->type() == QEvent::MouseButtonDblClick)) {
    auto *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() == Qt::LeftButton && mcpDiscoverModel_) {
      const QModelIndex index = mcpDiscoverList_->indexAt(mouse->pos());
      if (!index.isValid()) return false;
      const McpRegistryEntry entry = mcpDiscoverModel_->entryAt(index.row());
      if (entry.id.isEmpty()) return false;
      const QRect action = mcpDiscoverActionRect(mcpDiscoverList_->visualRect(index));
      if (event->type() == QEvent::MouseButtonRelease && action.contains(mouse->pos())) {
        const QString state = index.data(McpDiscoverModel::StateRole).toString();
        if (state == QStringLiteral("add")) {
          quickAddRegistryEntry(entry);
        } else if (state == QStringLiteral("needs-sign-in")) {
          QJsonObject root;
          if (parseMcpObject(&root, nullptr) && root.contains(entry.id))
            emit mcpAuthRequested(entry.id);
          else
            openRegistryDetails(entry);
        } else if (state == QStringLiteral("failed")) {
          QDesktopServices::openUrl(QUrl::fromLocalFile(Logger::instance().filePath()));
        } else {
          openRegistryDetails(entry);
        }
      } else {
        openRegistryDetails(entry);
      }
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

QWidget *SettingsDialog::addSettingRow(QVBoxLayout *layout, int pageIndex, const QString &title,
                                       const QString &hintText, QWidget *control)
{
  if (control) {
    if (qobject_cast<QLineEdit *>(control) || qobject_cast<QComboBox *>(control)
        || qobject_cast<QAbstractSpinBox *>(control) || qobject_cast<QTextEdit *>(control)
        || qobject_cast<QPlainTextEdit *>(control)) {
      control->setFixedWidth(kFieldWidth);
    }
  }
  auto *row = new SettingsRow(title, hintText, control, pageIndex);
  layout->addWidget(row);
  return row;
}

QVBoxLayout *SettingsDialog::addSection(QVBoxLayout *layout, const QString &title,
                                        const QString &subtitle)
{
  layout->addWidget(new SectionHeader(title, subtitle));
  auto *section = new QVBoxLayout;
  section->setContentsMargins(0, 0, 0, 0);
  section->setSpacing(0);
  layout->addLayout(section);
  return section;
}

void SettingsDialog::indexPageKeywords()
{
  pageKeywords_.clear();
  if (!stack_ || !nav_) return;
  for (int row = 0; row < stack_->count(); ++row) {
    auto *scroll = qobject_cast<QScrollArea *>(stack_->widget(row));
    QWidget *page = scroll ? scroll->widget() : stack_->widget(row);
    QStringList words;
    if (page) {
      for (QLabel *label : page->findChildren<QLabel *>()) {
        const QString text = label->text();
        words << (text.contains(QLatin1Char('<'))
                      ? QTextDocumentFragment::fromHtml(text).toPlainText()
                      : text);
      }
      for (QLineEdit *edit : page->findChildren<QLineEdit *>()) words << edit->placeholderText();
      for (QComboBox *combo : page->findChildren<QComboBox *>()) {
        for (int i = 0; i < combo->count(); ++i) words << combo->itemText(i);
      }
      for (QPushButton *button : page->findChildren<QPushButton *>()) words << button->text();
      for (QAbstractButton *button : page->findChildren<QAbstractButton *>()) {
        if (!button->accessibleName().isEmpty()) words << button->accessibleName();
      }
      for (QPlainTextEdit *edit : page->findChildren<QPlainTextEdit *>())
        words << edit->placeholderText();
      for (QTextEdit *edit : page->findChildren<QTextEdit *>()) words << edit->placeholderText();
    }
    pageKeywords_ << words.join(QLatin1Char(' ')).toLower();
  }
}

void SettingsDialog::filterNav(const QString &query)
{
  if (!nav_) return;
  const QStringList tokens = query.trimmed().toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
  int firstVisible = -1;
  for (int row = 0; row < nav_->count(); ++row) {
    QListWidgetItem *item = nav_->item(row);
    const QString haystack =
        item->text().toLower() + QLatin1Char(' ') + pageKeywords_.value(row);
    bool match = true;
    for (const QString &token : tokens) {
      if (!haystack.contains(token)) {
        match = false;
        break;
      }
    }
    item->setHidden(!match);
    if (match && firstVisible < 0) firstVisible = row;
  }
  if (searchEmpty_) searchEmpty_->setVisible(firstVisible < 0);
  if (firstVisible >= 0
      && (nav_->currentRow() < 0 || nav_->item(nav_->currentRow())->isHidden())) {
    nav_->setCurrentRow(firstVisible);
  }
  nav_->doItemsLayout();
  nav_->viewport()->update();
}

void SettingsDialog::cycleTab(int step)
{
  if (!nav_ || nav_->count() == 0) return;
  const int count = nav_->count();
  int row = nav_->currentRow();
  for (int i = 0; i < count; ++i) {
    row = (row + step + count) % count;
    if (!nav_->item(row)->isHidden()) {
      nav_->setCurrentRow(row);
      break;
    }
  }
}

// Cancel/Esc/backdrop/close: confirm before throwing away edits.
void SettingsDialog::requestClose()
{
  if (!confirmDiscard()) return;
  emit cancelled();
}

bool SettingsDialog::confirmDiscard()
{
  if (!isDirty()) return true;
  return glassConfirm(this, QStringLiteral("Discard changes?"),
                      QStringLiteral("Your settings changes haven't been saved. Discard them?"),
                      QStringLiteral("Discard"), true);
}

QHash<const QObject *, QVariant> SettingsDialog::snapshotValues() const
{
  QHash<const QObject *, QVariant> values;
  const auto skip = [this](const QObject *object) {
    return object == search_ || object == secretNameEdit_ || object == secretValueEdit_
        || object == roleEditor_ || object->property("mcpListSwitch").toBool()
        || object->property("ignoreDirty").toBool();
  };
  for (QLineEdit *edit : findChildren<QLineEdit *>()) {
    if (skip(edit)) continue;
    if (qobject_cast<QAbstractSpinBox *>(edit->parentWidget())) continue;
    values.insert(edit, edit->text());
  }
  for (QComboBox *combo : findChildren<QComboBox *>()) values.insert(combo, combo->currentIndex());
  for (QSlider *slider : findChildren<QSlider *>()) values.insert(slider, slider->value());
  for (QSpinBox *spin : findChildren<QSpinBox *>()) values.insert(spin, spin->value());
  for (QDoubleSpinBox *spin : findChildren<QDoubleSpinBox *>())
    values.insert(spin, spin->value());
  for (QTextEdit *text : findChildren<QTextEdit *>()) values.insert(text, text->toPlainText());
  for (QPlainTextEdit *text : findChildren<QPlainTextEdit *>()) {
    if (skip(text)) continue;
    values.insert(text, text->toPlainText());
  }
  for (QAbstractButton *button : findChildren<QAbstractButton *>()) {
    if (skip(button)) continue;
    if (button->isCheckable()) values.insert(button, button->isChecked());
  }
  return values;
}

QString SettingsDialog::specialState() const
{
  QStringList drafts;
  for (auto it = secretDraft_.constBegin(); it != secretDraft_.constEnd(); ++it)
    drafts << it.key() + QLatin1Char('=') + it.value();
  drafts.sort();
  QStringList removed(secretRemoved_.constBegin(), secretRemoved_.constEnd());
  removed.sort();
  QStringList disabledSkills;
  for (const QString &name : draft_.disabledSkills) {
    const QString key = name.trimmed().toLower();
    if (!key.isEmpty() && !disabledSkills.contains(key)) disabledSkills.append(key);
  }
  disabledSkills.sort();
  return QStringList{
             activeEngine_,
             themePicker_ ? themePicker_->current() : QString(),
             keyCleared_ ? QStringLiteral("cleared") : QString(),
             draft_.signedIn ? QStringLiteral("in") : QStringLiteral("out"),
             draft_.profileName,
             draft_.profileEmail,
             drafts.join(QLatin1Char('\n')),
             removed.join(QLatin1Char('\n')),
             pricingState(),
             backgroundChoice_,
             draft_.customBackground,
             disabledSkills.join(QLatin1Char('\n')),
         }
      .join(QChar(0x1f));
}

bool SettingsDialog::isDirty() const
{
  if (baseline_.isEmpty() && baselineSpecial_.isEmpty()) return false;
  const QHash<const QObject *, QVariant> current = snapshotValues();
  for (auto it = baseline_.constBegin(); it != baseline_.constEnd(); ++it) {
    if (current.value(it.key()) != it.value()) return true;
  }
  return specialState() != baselineSpecial_;
}

void SettingsDialog::updateDirtyState()
{
  if (!saveButton_) return;
  const bool dirty = isDirty();
  saveButton_->setEnabled(dirty);

  QVector<int> counts(11, 0);
  const QHash<const QObject *, QVariant> current = snapshotValues();
  QSet<QWidget *> changedRows;
  for (auto it = baseline_.constBegin(); it != baseline_.constEnd(); ++it) {
    if (current.value(it.key()) == it.value()) continue;
    auto *widget = qobject_cast<QWidget *>(const_cast<QObject *>(it.key()));
    for (QWidget *ancestor = widget; ancestor; ancestor = ancestor->parentWidget()) {
      if (ancestor->property("settingsRow").toBool()) {
        changedRows.insert(ancestor);
        break;
      }
    }
  }
  for (QWidget *row : findChildren<QWidget *>()) {
    if (!row->property("settingsRow").toBool() || row->property("dynamicRow").toBool()) continue;
    const bool changed = changedRows.contains(row);
    if (row->property("changed").toBool() != changed) {
      row->setProperty("changed", changed);
      row->update();
    }
    if (changed) {
      const int page = qBound(0, row->property("pageIndex").toInt(), counts.size() - 1);
      ++counts[page];
    }
  }
  static const int specialPages[] = {2, 1, 2, 7, 7, 7, 6, 6, 2, 1, 1, 9};
  const QStringList baseParts = baselineSpecial_.split(QChar(0x1f));
  const QStringList nowParts = specialState().split(QChar(0x1f));
  const int specialCount = qMin(baseParts.size(), nowParts.size());
  for (int i = 0; i < specialCount; ++i) {
    if (baseParts.at(i) == nowParts.at(i)) continue;
    const int page = i < int(sizeof(specialPages) / sizeof(specialPages[0])) ? specialPages[i] : 0;
    ++counts[page];
  }

  int total = 0;
  for (int i = 0; i < counts.size(); ++i) {
    total += counts.at(i);
    if (nav_ && i < nav_->count()) nav_->item(i)->setData(NavDelegate::CountRole, counts.at(i));
  }
  if (nav_) nav_->viewport()->update();
  if (dirtyLabel_) {
    if (total == 0)
      dirtyLabel_->setText(QStringLiteral("All changes saved"));
    else if (total == 1)
      dirtyLabel_->setText(QStringLiteral("1 unsaved change"));
    else
      dirtyLabel_->setText(QStringLiteral("%1 unsaved changes").arg(total));
  }
}

QWidget *SettingsDialog::buildGeneralPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("General")));
  layout->addSpacing(4);
  layout->addWidget(subtitleLabel(QStringLiteral("Workspace and notification preferences.")));

  auto sliderHost = [page](QSlider *slider, QLabel *value) {
    auto *host = new QWidget(page);
    host->setFixedWidth(kFieldWidth);
    auto *hostLayout = new QHBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(8);
    hostLayout->addWidget(slider, 1);
    hostLayout->addWidget(value);
    return host;
  };

  QVBoxLayout *profile = addSection(layout, QStringLiteral("Profile"),
                                    QStringLiteral("Shown on tasks and comments."));
  profileName_ = new QLabel(draft_.profileName.isEmpty() ? QStringLiteral("Not signed in")
                                                         : draft_.profileName,
                            page);
  profileName_->setFont(uiFont(13));
  profileName_->setProperty("role", QStringLiteral("body"));
  profileName_->setTextFormat(Qt::PlainText);
  profileName_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  profileName_->setMaximumWidth(kFieldWidth);
  addSettingRow(profile, 0, QStringLiteral("Display name"), QString(), profileName_);
  profileEmail_ = new QLabel(draft_.profileEmail.isEmpty() ? QStringLiteral("Not signed in")
                                                           : draft_.profileEmail,
                             page);
  profileEmail_->setFont(uiFont(13));
  profileEmail_->setProperty("role", QStringLiteral("body"));
  profileEmail_->setTextFormat(Qt::PlainText);
  profileEmail_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  profileEmail_->setMaximumWidth(kFieldWidth);
  addSettingRow(profile, 0, QStringLiteral("Email"), QString(), profileEmail_);

  QVBoxLayout *workspace = addSection(layout, QStringLiteral("Workspace"),
                                      QStringLiteral("Where tasks and chat history are kept."));
  sidebarWidth_ = new QSlider(Qt::Horizontal, page);
  sidebarWidth_->setRange(264, 420);
  sidebarWidth_->setSingleStep(4);
  sidebarWidth_->setValue(draft_.sidebarWidth);
  auto *sidebarValue = new QLabel(QStringLiteral("%1px").arg(draft_.sidebarWidth), page);
  sidebarValue->setFont(uiFont(11));
  sidebarValue->setProperty("role", QStringLiteral("muted"));
  connect(sidebarWidth_, &QSlider::valueChanged, sidebarValue, [sidebarValue](int value) {
    sidebarValue->setText(QStringLiteral("%1px").arg(value));
  });
  addSettingRow(workspace, 0, QStringLiteral("Sidebar width"), QString(),
                sliderHost(sidebarWidth_, sidebarValue));

  language_ = new QComboBox(page);
  language_->addItem(QStringLiteral("English"), QStringLiteral("en"));
  language_->addItem(QStringLiteral("हिन्दी"), QStringLiteral("hi"));
  language_->addItem(QStringLiteral("日本語"), QStringLiteral("ja"));
  language_->addItem(QStringLiteral("中文"), QStringLiteral("zh"));
  const int languageIndex = language_->findData(draft_.language);
  language_->setCurrentIndex(languageIndex < 0 ? 0 : languageIndex);
  styleField(language_);
  addSettingRow(workspace, 0, QStringLiteral("Language"), QString(), language_);

  QVBoxLayout *notifications = addSection(
      layout, QStringLiteral("Notifications"),
      QStringLiteral("Optional desktop alerts when a long task finishes."));
  notifications_ = new SwitchButton(page);
  notifications_->initChecked(draft_.notifications);
  addSettingRow(notifications, 0, QStringLiteral("Background OS notifications"),
                QStringLiteral("Also use the operating system notification centre when LazyCode is open "
                               "but unfocused. In-app notifications use the custom notification component; "
                               "when the app is minimized or closed, OS notifications are always used."),
                notifications_);

  layout->addStretch(1);
  return page;
}

QWidget *SettingsDialog::buildAppearancePage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("Appearance")));
  layout->addSpacing(4);
  layout->addWidget(subtitleLabel(
      QStringLiteral("Theme, typography, motion and the Home screen background.")));

  auto sliderHost = [page](QSlider *slider, QLabel *value) {
    auto *host = new QWidget(page);
    host->setFixedWidth(kFieldWidth);
    auto *hostLayout = new QHBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(8);
    hostLayout->addWidget(slider, 1);
    hostLayout->addWidget(value);
    return host;
  };

  QVBoxLayout *themeSection = addSection(layout, QStringLiteral("Theme"),
                                         QStringLiteral("Previewed immediately; saved with Save changes."));
  const bool hasCustom = !draft_.customBackground.isEmpty() || backdrop::active();
  themePicker_ = new ThemePicker(hasCustom ? QStringLiteral("custom") : draft_.theme, page);
  themeChoice_ = draft_.theme;
  themePicker_->setFixedWidth(440);
  themePicker_->onChanged = [this](const QString &id) {
    if (id == QStringLiteral("custom")) {
      if (draft_.customBackground.isEmpty() && backgroundUpload_) {
        backgroundUpload_->click();
      }
      return;
    }
    themeChoice_ = id;
    if (!draft_.customBackground.isEmpty() || backdrop::active()) {
      discardBackgroundDraft();
      backgroundChoice_.clear();
      backgroundImageTouched_ = true;
      draft_.customBackground.clear();
      applyBackgroundPreview();
      emit customBackgroundChanged(QString());
    }
    ThemeManager::instance().applyCustom(id);
    updateDirtyState();
  };
  addSettingRow(themeSection, 1, QStringLiteral("Colour theme"), QString(), themePicker_);

  QVBoxLayout *interfaceSection = addSection(layout, QStringLiteral("Interface"),
                                             QStringLiteral("Typography, density and motion."));
  fontSize_ = new QSlider(Qt::Horizontal, page);
  fontSize_->setRange(11, 20);
  fontSize_->setSingleStep(1);
  fontSize_->setValue(draft_.fontSize);
  auto *fontSizeValue = new QLabel(QStringLiteral("%1px").arg(draft_.fontSize), page);
  fontSizeValue->setFont(uiFont(11));
  fontSizeValue->setProperty("role", QStringLiteral("muted"));
  connect(fontSize_, &QSlider::valueChanged, fontSizeValue, [fontSizeValue](int value) {
    fontSizeValue->setText(QStringLiteral("%1px").arg(value));
  });
  addSettingRow(interfaceSection, 1, QStringLiteral("Interface scale"),
                QStringLiteral("Base text size."), sliderHost(fontSize_, fontSizeValue));

  uiScale_ = new QComboBox(page);
  uiScale_->addItem(QStringLiteral("Automatic (%1%)")
                        .arg(metrics::automaticUiScaleForScreen(QGuiApplication::primaryScreen())),
                    0);
  for (int percent = 80; percent <= 200; percent += 10)
    uiScale_->addItem(QStringLiteral("%1%").arg(percent), percent);
  uiScale_->setCurrentIndex(qMax(0, uiScale_->findData(draft_.uiScale)));
  uiScale_->setToolTip(QStringLiteral(
      "Zooms the whole interface (text, icons, spacing). Automatic fits it to your screen size "
      "and system scale. Applies after restarting LazyCode."));
  styleField(uiScale_);
  addSettingRow(interfaceSection, 1, QStringLiteral("UI scale"),
                QStringLiteral("Applies after restarting LazyCode."), uiScale_);

  density_ = new QComboBox(page);
  density_->addItem(QStringLiteral("Comfortable"), QStringLiteral("comfortable"));
  density_->addItem(QStringLiteral("Compact"), QStringLiteral("compact"));
  density_->setCurrentIndex(density_->findData(draft_.uiDensity) < 0 ? 0
                                                                      : density_->findData(draft_.uiDensity));
  styleField(density_);
  addSettingRow(interfaceSection, 1, QStringLiteral("Density"), QString(), density_);

  timelineDetail_ = new QComboBox(page);
  timelineDetail_->addItem(QStringLiteral("Detailed"), QStringLiteral("detailed"));
  timelineDetail_->addItem(QStringLiteral("Compact"), QStringLiteral("compact"));
  timelineDetail_->setCurrentIndex(
      timelineDetail_->findData(draft_.timelineDetail) < 0 ? 0
                                                          : timelineDetail_->findData(draft_.timelineDetail));
  styleField(timelineDetail_);
  addSettingRow(interfaceSection, 1, QStringLiteral("Timeline detail"),
                QStringLiteral("Group activity rows and collapse finished work."), timelineDetail_);

  sendKey_ = new QComboBox(page);
  sendKey_->addItems({QStringLiteral("Enter"), QStringLiteral("Ctrl / ⌘ + Enter")});
  sendKey_->setCurrentIndex(draft_.sendKey == QStringLiteral("mod-enter") ? 1 : 0);
  styleField(sendKey_);
  addSettingRow(interfaceSection, 1, QStringLiteral("Send message with"), QString(), sendKey_);

  animations_ = new SwitchButton(page);
  animations_->initChecked(draft_.animations);
  addSettingRow(interfaceSection, 1, QStringLiteral("Animations"),
                QStringLiteral("Reduce if motion feels distracting"), animations_);

  snowTheme_ = new SwitchButton(page);
  snowTheme_->setObjectName(QStringLiteral("snowThemeSwitch"));
  snowTheme_->initChecked(draft_.snowTheme);
  connect(snowTheme_, &QAbstractButton::toggled, this,
          [this](bool enabled) { emit snowThemeChanged(enabled); });
  addSettingRow(interfaceSection, 1, QStringLiteral("Snow theme"),
                QStringLiteral("Snow drift on the Home prompt and light snowfall on Home"), snowTheme_);

  QVBoxLayout *backgroundSection =
      addSection(layout, QStringLiteral("Background"),
                 QStringLiteral("A wallpaper shown sharp across the whole window, with frosted "
                                "glass components on top and behind the prompt on Home. Applies "
                                "immediately; kept locally in your LazyCode data folder."));

  // One unified background picker. A saved managed name whose file is
  // missing/corrupt falls back to the built-in background; saving from this
  // state cleans up the stale value.
  backgroundChoice_ = BackgroundStore::instance().resolve(draft_.backgroundImage).isEmpty()
      ? QString()
      : draft_.backgroundImage;
  if (!backgroundChoice_.isEmpty()) {
    const QString resolved = BackgroundStore::instance().resolve(backgroundChoice_);
    if (!resolved.isEmpty()) draft_.customBackground = resolved;
  } else if (!draft_.customBackground.isEmpty()
             && !QFileInfo::exists(draft_.customBackground)) {
    draft_.customBackground.clear();
  }
  auto *backgroundControls = new QWidget(page);
  backgroundControls->setFixedWidth(360);
  auto *backgroundControlsLayout = new QVBoxLayout(backgroundControls);
  backgroundControlsLayout->setContentsMargins(0, 0, 0, 0);
  backgroundControlsLayout->setSpacing(8);
  backgroundPreview_ = new BackgroundPreview(backgroundControls);
  backgroundControlsLayout->addWidget(backgroundPreview_);
  customBackgroundFile_ = new QLabel(backgroundControls);
  customBackgroundFile_->setFont(uiFont(11));
  customBackgroundFile_->setProperty("role", QStringLiteral("muted"));
  customBackgroundFile_->setWordWrap(true);
  backgroundControlsLayout->addWidget(customBackgroundFile_);
  auto *backgroundButtons = new QHBoxLayout;
  backgroundButtons->setContentsMargins(0, 0, 0, 0);
  backgroundButtons->setSpacing(8);
  backgroundUpload_ = new QPushButton(QStringLiteral("Upload image…"), backgroundControls);
  backgroundUpload_->setObjectName(QStringLiteral("customBackgroundUpload"));
  backgroundUpload_->setCursor(Qt::PointingHandCursor);
  backgroundRemove_ = new QPushButton(QStringLiteral("Use built-in"), backgroundControls);
  backgroundRemove_->setObjectName(QStringLiteral("customBackgroundRemove"));
  backgroundRemove_->setCursor(Qt::PointingHandCursor);
  backgroundButtons->addWidget(backgroundUpload_);
  backgroundButtons->addWidget(backgroundRemove_);
  backgroundButtons->addStretch(1);
  backgroundControlsLayout->addLayout(backgroundButtons);
  customBackgroundUpload_ = backgroundUpload_;
  customBackgroundRemove_ = backgroundRemove_;
  addSettingRow(backgroundSection, 1, QStringLiteral("Wallpaper"),
                QStringLiteral("PNG, JPEG or WebP up to 30 MB. The image is resized and "
                               "copied; your original file is left untouched. The window "
                               "wallpaper and accent colour are derived from it."),
                backgroundControls);

  backgroundBlur_ = new QSlider(Qt::Horizontal, page);
  backgroundBlur_->setRange(0, 100);
  backgroundBlur_->setSingleStep(5);
  backgroundBlur_->setValue(qBound(0, draft_.backgroundBlur, 100));
  auto *backgroundBlurValue = new QLabel(QStringLiteral("%1%").arg(backgroundBlur_->value()), page);
  backgroundBlurValue->setFont(uiFont(11));
  backgroundBlurValue->setProperty("role", QStringLiteral("muted"));
  backgroundBlurValue->setMinimumWidth(32);
  backgroundBlurValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  connect(backgroundBlur_, &QSlider::valueChanged, this, [this, backgroundBlurValue](int value) {
    backgroundBlurValue->setText(QStringLiteral("%1%").arg(value));
    applyBackgroundPreview();
  });
  addSettingRow(backgroundSection, 1, QStringLiteral("Background blur"),
                QStringLiteral("Blurs the window wallpaper. 0 keeps the image sharp."),
                sliderHost(backgroundBlur_, backgroundBlurValue));

  backgroundDim_ = new QSlider(Qt::Horizontal, page);
  backgroundDim_->setRange(20, 80);
  backgroundDim_->setSingleStep(5);
  backgroundDim_->setValue(qBound(20, draft_.backgroundDim, 80));
  auto *backgroundDimValue = new QLabel(QStringLiteral("%1%").arg(backgroundDim_->value()), page);
  backgroundDimValue->setObjectName(QStringLiteral("backgroundDimValue"));
  backgroundDimValue->setFont(uiFont(11));
  backgroundDimValue->setProperty("role", QStringLiteral("muted"));
  backgroundDimValue->setMinimumWidth(32);
  backgroundDimValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  connect(backgroundDim_, &QSlider::valueChanged, this, [this](int) { applyBackgroundPreview(); });
  addSettingRow(backgroundSection, 1, QStringLiteral("Darkness"),
                QStringLiteral("Dims the window wallpaper so text and controls stay readable. "
                               "Bright images are darkened further on their own."),
                sliderHost(backgroundDim_, backgroundDimValue));

  backgroundFocused_ = new SwitchButton(page);
  backgroundFocused_->initChecked(draft_.backgroundFocused);
  connect(backgroundFocused_, &QAbstractButton::toggled, this,
          [this](bool) { applyBackgroundPreview(); });
  addSettingRow(backgroundSection, 1, QStringLiteral("Focus on the prompt"),
                QStringLiteral("Hide the welcome heading and suggestion cards while a custom "
                               "background is shown."),
                backgroundFocused_);

  backgroundModel_ = new QLineEdit(draft_.backgroundImageModel, page);
  backgroundModel_->setObjectName(QStringLiteral("backgroundModel"));
  backgroundModel_->setPlaceholderText(QStringLiteral("gpt-image-1"));
  backgroundModel_->setAccessibleName(QStringLiteral("Background image model"));
  addSettingRow(backgroundSection, 1, QStringLiteral("Image model"),
                QStringLiteral("OpenAI-compatible Images API model used for AI generation "
                               "(for example gpt-image-1). It never falls back to the chat model."),
                backgroundModel_);

  backgroundBaseUrl_ = new QLineEdit(draft_.backgroundImageBaseUrl, page);
  backgroundBaseUrl_->setObjectName(QStringLiteral("backgroundBaseUrl"));
  backgroundBaseUrl_->setPlaceholderText(QStringLiteral("Same as Models & provider endpoint"));
  backgroundBaseUrl_->setAccessibleName(QStringLiteral("Background image API endpoint"));
  addSettingRow(backgroundSection, 1, QStringLiteral("Image API endpoint"),
                QStringLiteral("Optional /v1 base URL for the Images API. Leave empty to use the "
                               "Models & provider endpoint."),
                backgroundBaseUrl_);

  auto *generateControls = new QWidget(page);
  generateControls->setFixedWidth(360);
  auto *generateLayout = new QVBoxLayout(generateControls);
  generateLayout->setContentsMargins(0, 0, 0, 0);
  generateLayout->setSpacing(6);
  backgroundPrompt_ = new QTextEdit(generateControls);
  backgroundPrompt_->setObjectName(QStringLiteral("backgroundPrompt"));
  backgroundPrompt_->setFixedHeight(64);
  backgroundPrompt_->setPlaceholderText(QStringLiteral("Describe the background image you want…"));
  backgroundPrompt_->setPlainText(draft_.backgroundImagePrompt);
  backgroundPrompt_->setAccessibleName(QStringLiteral("Background generation prompt"));
  generateLayout->addWidget(backgroundPrompt_);
  backgroundUseRef_ = new QCheckBox(QStringLiteral("Use current image as reference"),
                                    generateControls);
  backgroundUseRef_->setObjectName(QStringLiteral("backgroundUseReference"));
  backgroundUseRef_->setProperty("ignoreDirty", true);
  backgroundUseRef_->setToolTip(
      QStringLiteral("Edit the selected background image instead of generating from scratch."));
  backgroundUseRef_->setEnabled(false);
  generateLayout->addWidget(backgroundUseRef_);
  auto *generateRow = new QHBoxLayout;
  generateRow->setContentsMargins(0, 0, 0, 0);
  generateRow->setSpacing(8);
  backgroundGenerate_ = new QPushButton(QStringLiteral("Generate draft"), generateControls);
  backgroundGenerate_->setObjectName(QStringLiteral("backgroundGenerate"));
  backgroundGenerate_->setCursor(Qt::PointingHandCursor);
  generateRow->addWidget(backgroundGenerate_);
  backgroundStatus_ = new QLabel(generateControls);
  backgroundStatus_->setObjectName(QStringLiteral("backgroundStatus"));
  backgroundStatus_->setWordWrap(true);
  backgroundStatus_->setFont(uiFont(11));
  backgroundStatus_->setProperty("role", QStringLiteral("muted"));
  backgroundStatus_->setVisible(false);
  generateRow->addWidget(backgroundStatus_, 1);
  generateLayout->addLayout(generateRow);
  addSettingRow(backgroundSection, 1, QStringLiteral("Generate with AI"),
                QStringLiteral("Creates a draft image for preview; choose Save changes to keep it. "
                               "The saved background is not replaced automatically."),
                generateControls);
  connect(backgroundGenerate_, &QPushButton::clicked, this, [this] {
    if (generationRunning_) cancelBackgroundGeneration();
    else startBackgroundGeneration();
  });

  connect(backgroundUpload_, &QPushButton::clicked, this, [this] {
    const QString file = QFileDialog::getOpenFileName(
        this, QStringLiteral("Choose a background image"), QString(),
        QStringLiteral("Images (*.png *.jpg *.jpeg *.webp)"));
    if (file.isEmpty()) {
      if (themePicker_ && draft_.customBackground.isEmpty())
        themePicker_->setChosenId(themeChoice_);
      return;
    }
    if (backgroundUpload_) backgroundUpload_->setEnabled(false);
    if (customBackgroundFile_) customBackgroundFile_->setText(QStringLiteral("Loading image…"));
    struct ImportResult {
      QString staged;
      QString resolved;
      QString error;
      QImage decoded;
    };
    auto *watcher = new QFutureWatcher<ImportResult>(this);
    QPointer<SettingsDialog> self(this);
    connect(watcher, &QFutureWatcher<ImportResult>::finished, this, [self, watcher] {
      const ImportResult res = watcher->result();
      watcher->deleteLater();
      if (!self) return;
      if (self->backgroundUpload_) self->backgroundUpload_->setEnabled(true);
      if (res.staged.isEmpty()) {
        self->applyBackgroundPreview();
        glassAlert(self, QStringLiteral("Background image"),
                   res.error.isEmpty() ? QStringLiteral("That image could not be used.") : res.error);
        return;
      }
      self->discardBackgroundDraft();
      self->backgroundChoice_ = res.staged;
      self->backgroundImageTouched_ = true;
      self->draft_.customBackground = res.resolved;
      if (!res.decoded.isNull())
        backdrop::loadImage(res.decoded, res.resolved);
      if (self->themePicker_) self->themePicker_->setChosenId(QStringLiteral("custom"));
      self->applyBackgroundPreview();
      emit self->customBackgroundChanged(res.resolved);
      self->setBackgroundStatus(QString(), false);
      self->updateDirtyState();
    });
    watcher->setFuture(QtConcurrent::run([file] {
      ImportResult out;
      out.staged = BackgroundStore::instance().stageImport(file, &out.error);
      if (!out.staged.isEmpty()) {
        out.resolved = BackgroundStore::instance().resolve(out.staged);
        QImage img(file);
        if (!img.isNull() && (img.width() > 2560 || img.height() > 2560))
          img = img.scaled(2560, 2560, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        out.decoded = img;
      }
      return out;
    }));
  });
  connect(backgroundRemove_, &QPushButton::clicked, this, [this] {
    discardBackgroundDraft();
    if (!pendingCustomBackground_.isEmpty()) {
      QFile::remove(pendingCustomBackground_);
      pendingCustomBackground_.clear();
    }
    backgroundChoice_.clear();
    backgroundImageTouched_ = true;
    draft_.customBackground.clear();
    if (themePicker_) themePicker_->setChosenId(themeChoice_);
    applyBackgroundPreview();
    emit customBackgroundChanged(QString());
    setBackgroundStatus(QString(), false);
    updateDirtyState();
  });

  applyBackgroundPreview();

  layout->addStretch(1);
  return page;
}

void SettingsDialog::applyBackgroundPreview()
{
  if (!backgroundPreview_ || !backgroundDim_ || !backgroundBlur_) return;
  QString path = backgroundChoice_.isEmpty()
      ? QString()
      : BackgroundStore::instance().resolve(backgroundChoice_);
  if (path.isEmpty() && !draft_.customBackground.isEmpty()
      && QFileInfo::exists(draft_.customBackground)) {
    path = draft_.customBackground;
  }
  const int dim = backgroundDim_->value();
  const int blur = backgroundBlur_ ? backgroundBlur_->value() : 60;
  const bool focused = backgroundFocused_ && backgroundFocused_->isChecked();
  backgroundPreview_->setPreview(path, dim, blur);
  // Say so when the image is shown darker than the slider asks for.
  if (auto *value = backgroundDim_ ? backgroundDim_->parentWidget()->findChild<QLabel *>(
                                         QStringLiteral("backgroundDimValue"))
                                   : nullptr) {
    const int shown = backgroundPreview_->effectiveDim();
    value->setText(shown > dim ? QStringLiteral("%1% (auto %2%)").arg(dim).arg(shown)
                               : QStringLiteral("%1%").arg(dim));
  }
  BackgroundStore::instance().previewPath(path, dim, focused);
  backdrop::setLook(blur, dim);
  emit backgroundLookChanged(blur, dim);
  if (customBackgroundFile_) {
    customBackgroundFile_->setText(path.isEmpty() ? QStringLiteral("Built-in background")
                                                  : QFileInfo(path).fileName());
  }
  if (backgroundRemove_) backgroundRemove_->setEnabled(!path.isEmpty());
  if (backgroundUseRef_) {
    const bool hasImage = !path.isEmpty();
    backgroundUseRef_->setEnabled(hasImage);
    if (!hasImage) backgroundUseRef_->setChecked(false);
  }
}

void SettingsDialog::discardBackgroundDraft()
{
  if (BackgroundStore::validStagedName(backgroundChoice_)) {
    BackgroundStore::instance().discardStaged(backgroundChoice_);
  }
}

void SettingsDialog::setBackgroundStatus(const QString &text, bool error)
{
  if (!backgroundStatus_) return;
  backgroundStatus_->setText(text);
  backgroundStatus_->setProperty("role",
                                 error ? QStringLiteral("error") : QStringLiteral("accent"));
  backgroundStatus_->style()->unpolish(backgroundStatus_);
  backgroundStatus_->style()->polish(backgroundStatus_);
  backgroundStatus_->setVisible(!text.isEmpty());
}

void SettingsDialog::startBackgroundGeneration()
{
  if (generationRunning_) return;
  const QString prompt = backgroundPrompt_ ? backgroundPrompt_->toPlainText().trimmed() : QString();
  const QString model = backgroundModel_ ? backgroundModel_->text().trimmed() : QString();
  QString base = backgroundBaseUrl_ ? backgroundBaseUrl_->text().trimmed() : QString();
  if (base.isEmpty()) base = baseUrl_ ? baseUrl_->text().trimmed() : draft_.baseUrl.trimmed();
  if (prompt.isEmpty()) {
    setBackgroundStatus(QStringLiteral("Describe the background image you want to generate."), true);
    if (backgroundPrompt_) backgroundPrompt_->setFocus();
    return;
  }
  if (model.isEmpty()) {
    setBackgroundStatus(QStringLiteral("Set an image model to generate a background."), true);
    if (backgroundModel_) backgroundModel_->setFocus();
    return;
  }
  if (base.isEmpty()) {
    setBackgroundStatus(
        QStringLiteral("Set an image API endpoint, or set a Models & provider endpoint first."), true);
    return;
  }
  const bool useReference =
      backgroundUseRef_ && backgroundUseRef_->isEnabled() && backgroundUseRef_->isChecked();
  const QString referencePath = useReference
      ? BackgroundStore::instance().resolve(backgroundChoice_) : QString();
  if (useReference && referencePath.isEmpty()) {
    setBackgroundStatus(
        QStringLiteral("There is no current custom background to use as a reference."), true);
    return;
  }

  QString key = apiKey();
  if (base.contains(QStringLiteral("chat.lazyconverter.space"))
      || base.contains(QStringLiteral("127.0.0.1:8787"))) {
    key = SecretStore::get(QStringLiteral("websiteToken"), paths::secretsFile());
  }
  if (key.trimmed().isEmpty()) {
    key = SecretStore::get(QStringLiteral("apiKey"), paths::secretsFile());
  }

  BackgroundGenerationRequest request;
  request.baseUrl = base;
  request.apiKey = key;
  request.model = model;
  request.prompt = prompt;
  request.useReference = useReference;
  request.referencePath = referencePath;

  generationCancel_ = std::make_shared<std::atomic_bool>(false);
  const auto cancelFlag = generationCancel_;
  request.isCancelled = [cancelFlag] { return cancelFlag->load(); };

  generationRunning_ = true;
  if (backgroundGenerate_) {
    backgroundGenerate_->setEnabled(true);
    backgroundGenerate_->setText(QStringLiteral("Cancel"));
  }
  setBackgroundStatus(QStringLiteral("Generating…"), false);

  auto *watcher = new QFutureWatcher<BackgroundGenerationResult>(this);
  connect(watcher, &QFutureWatcher<BackgroundGenerationResult>::finished, this,
          [this, watcher] {
            const BackgroundGenerationResult result = watcher->result();
            watcher->deleteLater();
            generationRunning_ = false;
            generationCancel_.reset();
            if (backgroundGenerate_) {
              backgroundGenerate_->setEnabled(true);
              backgroundGenerate_->setText(QStringLiteral("Generate draft"));
            }
            if (!result.ok) {
              setBackgroundStatus(
                  result.error.isEmpty()
                      ? QStringLiteral("The background image could not be generated.")
                      : result.error,
                  true);
              return;
            }
            QString stageError;
            const QString staged =
                BackgroundStore::instance().stageImage(result.imageBytes, &stageError);
            if (staged.isEmpty()) {
              setBackgroundStatus(
                  stageError.isEmpty() ? QStringLiteral("The generated image could not be saved.")
                                       : stageError,
                  true);
              return;
            }
            discardBackgroundDraft();
            backgroundChoice_ = staged;
            backgroundImageTouched_ = true;
            const QString resolved = BackgroundStore::instance().resolve(staged);
            draft_.customBackground = resolved;
            applyBackgroundPreview();
            emit customBackgroundChanged(resolved);
            setBackgroundStatus(
                QStringLiteral("Draft generated. Choose Save changes to keep it."), false);
            updateDirtyState();
          });
  watcher->setFuture(QtConcurrent::run([request] { return BackgroundGenerator::generate(request); }));
}

void SettingsDialog::cancelBackgroundGeneration()
{
  if (!generationRunning_) return;
  if (generationCancel_) generationCancel_->store(true);
  if (backgroundGenerate_) backgroundGenerate_->setEnabled(false);
  setBackgroundStatus(QStringLiteral("Cancelling…"), false);
}

void SettingsDialog::adoptBackgroundDraft(const QString &stagedName, const QString &note)
{
  if (!BackgroundStore::validStagedName(stagedName)
      || BackgroundStore::instance().resolve(stagedName).isEmpty()) {
    BackgroundStore::instance().discardStaged(stagedName);
    return;
  }
  discardBackgroundDraft();
  backgroundChoice_ = stagedName;
  backgroundImageTouched_ = true;
  const QString resolved = BackgroundStore::instance().resolve(stagedName);
  draft_.customBackground = resolved;
  applyBackgroundPreview();
  emit customBackgroundChanged(resolved);
  setBackgroundStatus(
      note.isEmpty()
          ? QStringLiteral("Assistant-generated draft ready. Choose Save changes to keep it.")
          : note,
      false);
  updateDirtyState();
}

void SettingsDialog::addPricingRow(const QString &model, double input, double output, double cache)
{
  if (!pricingLayout_ || !pricingHost_) return;
  PricingRow row;
  row.host = new QWidget(pricingHost_);
  row.host->setObjectName(QStringLiteral("pricingRow"));
  auto *layout = new QHBoxLayout(row.host);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(6);

  row.model = new QLineEdit(model, row.host);
  row.model->setObjectName(QStringLiteral("pricingModel"));
  row.model->setPlaceholderText(QStringLiteral("provider/model"));
  row.model->setFont(codeFont(11));
  styleField(row.model);
  row.model->setFont(codeFont(11));
  layout->addWidget(row.model, 1);

  const auto makeSpin = [&row, this](double value, const QString &objectName,
                                     const QString &tip) -> QDoubleSpinBox * {
    auto *spin = new QDoubleSpinBox(row.host);
    spin->setObjectName(objectName);
    spin->setRange(0.0, 10000.0);
    spin->setDecimals(4);
    spin->setSingleStep(0.01);
    spin->setValue(qMax(0.0, value));
    spin->setFixedWidth(88);
    spin->setAlignment(Qt::AlignRight);
    spin->setToolTip(tip);
    spin->setAccessibleName(tip);
    styleField(spin);
    connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this](double) { updateDirtyState(); });
    return spin;
  };
  row.input = makeSpin(input, QStringLiteral("pricingInput"), QStringLiteral("Input price per 1M tokens (USD)"));
  row.output = makeSpin(output, QStringLiteral("pricingOutput"), QStringLiteral("Output price per 1M tokens (USD)"));
  row.cache = makeSpin(cache, QStringLiteral("pricingCache"), QStringLiteral("Cache price per 1M tokens (USD)"));
  layout->addWidget(row.input, 0);
  layout->addWidget(row.output, 0);
  layout->addWidget(row.cache, 0);

  auto *remove = new QPushButton(QStringLiteral("Remove"), row.host);
  remove->setObjectName(QStringLiteral("pricingRemove"));
  remove->setFlat(true);
  remove->setCursor(Qt::PointingHandCursor);
  remove->setFont(uiFont(11));
  remove->setProperty("role", QStringLiteral("danger"));
  remove->setFixedWidth(70);
  layout->addWidget(remove, 0);
  QWidget *host = row.host;
  connect(remove, &QPushButton::clicked, this, [this, host] {
    for (PricingRow &entry : pricingRows_) {
      if (entry.host != host) continue;
      entry.removed = true;
      entry.host->setVisible(false);
      break;
    }
    updateDirtyState();
  });
  connect(row.model, &QLineEdit::textChanged, this, [this](const QString &) { updateDirtyState(); });
  pricingLayout_->addWidget(row.host);
  pricingRows_.append(row);
}

QString SettingsDialog::pricingState() const
{
  QStringList rows;
  for (const PricingRow &row : pricingRows_) {
    if (!row.host || row.removed || !row.model || !row.input || !row.output || !row.cache) continue;
    rows << QStringLiteral("%1|%2|%3|%4")
                .arg(row.model->text().trimmed(),
                     QString::number(row.input->value(), 'f', 4),
                     QString::number(row.output->value(), 'f', 4),
                     QString::number(row.cache->value(), 'f', 4));
  }
  return rows.join(QLatin1Char('\n'));
}

QWidget *SettingsDialog::buildModelsPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("Models & provider")));
  layout->addSpacing(4);
  layout->addWidget(subtitleLabel(QStringLiteral("Where requests go and which model answers.")));

  const auto makeEyeButton = [this, page](QLineEdit *target) {
    auto *eye = new QPushButton(page);
    eye->setFlat(true);
    eye->setFixedSize(26, 26);
    eye->setCursor(Qt::PointingHandCursor);
    eye->setToolTip(QStringLiteral("Show key"));
    eye->setAccessibleName(QStringLiteral("Show key"));
    eye->setIcon(QIcon(iconPixmap(QStringLiteral("eye"), 13, theme().textTertiary, devicePixelRatioF())));
    connect(eye, &QPushButton::clicked, this, [eye, target] {
      const bool showing = target->echoMode() == QLineEdit::Password;
      target->setEchoMode(showing ? QLineEdit::Normal : QLineEdit::Password);
      eye->setAccessibleName(showing ? QStringLiteral("Hide key") : QStringLiteral("Show key"));
      eye->setToolTip(showing ? QStringLiteral("Hide key") : QStringLiteral("Show key"));
      eye->setIcon(QIcon(iconPixmap(QStringLiteral("eye"), 13,
                                    showing ? theme().violet : theme().textTertiary,
                                    eye->devicePixelRatioF())));
    });
    return eye;
  };
  const auto keyFieldRow = [this, page, makeEyeButton](QLineEdit *edit) {
    auto *host = new QWidget(page);
    host->setFixedWidth(kFieldWidth);
    auto *hostLayout = new QHBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(4);
    edit->setFixedWidth(kFieldWidth - 30);
    hostLayout->addWidget(edit, 1);
    hostLayout->addWidget(makeEyeButton(edit), 0, Qt::AlignVCenter);
    return host;
  };
  const auto sliderHost = [page](QSlider *slider, QLabel *value) {
    auto *host = new QWidget(page);
    host->setFixedWidth(kFieldWidth);
    auto *hostLayout = new QHBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(8);
    hostLayout->addWidget(slider, 1);
    hostLayout->addWidget(value);
    return host;
  };

  // Provider ---------------------------------------------------------------
  QVBoxLayout *provider = addSection(
      layout, QStringLiteral("Provider"),
      QStringLiteral("Any OpenAI-compatible chat completions endpoint."));
  struct Preset { QString id; QString label; QString url; QString model; };
  static const QVector<Preset> presets{
      {QStringLiteral("openai"), QStringLiteral("OpenAI"), QStringLiteral("https://api.openai.com/v1"), QStringLiteral("gpt-4o-mini")},
      {QStringLiteral("openrouter"), QStringLiteral("OpenRouter"), QStringLiteral("https://openrouter.ai/api/v1"), QStringLiteral("anthropic/claude-sonnet-4")},
      {QStringLiteral("ollama"), QStringLiteral("Ollama (local)"), QStringLiteral("http://127.0.0.1:11434/v1"), QStringLiteral("qwen2.5-coder:7b")},
      {QStringLiteral("lmstudio"), QStringLiteral("LM Studio"), QStringLiteral("http://127.0.0.1:1234/v1"), QStringLiteral("local-model")},
      {QStringLiteral("custom"), QStringLiteral("Custom"), QString(), QString()},
  };
  preset_ = new QComboBox(page);
  QString matchedPreset = QStringLiteral("custom");
  for (const Preset &preset : presets) {
    preset_->addItem(preset.label, preset.id);
    if (!preset.url.isEmpty() && draft_.baseUrl.startsWith(preset.url)) matchedPreset = preset.id;
  }
  preset_->setCurrentIndex(preset_->findData(matchedPreset));
  styleField(preset_);
  addSettingRow(provider, 2, QStringLiteral("Preset"), QString(), preset_);
  const QVector<Preset> presetsCopy = presets;
  connect(preset_, &QComboBox::currentIndexChanged, this, [this, presetsCopy](int index) {
    if (index < 0 || index >= presetsCopy.size()) return;
    const Preset &preset = presetsCopy.at(index);
    if (preset.id == QStringLiteral("custom")) return;
    if (baseUrl_ && !baseUrlTouched_) baseUrl_->setText(preset.url);
    if (model_ && !modelTouched_) model_->setText(preset.model);
  });

  baseUrl_ = new QLineEdit(draft_.baseUrl, page);
  baseUrl_->setPlaceholderText(QStringLiteral("https://chat.lazyconverter.space/v1"));
  baseUrl_->setFont(codeFont(12));
  styleField(baseUrl_);
  baseUrl_->setFont(codeFont(12));
  baseUrl_->setCursorPosition(0);
  connect(baseUrl_, &QLineEdit::textChanged, this, [this](const QString &) { baseUrlTouched_ = true; });
  addSettingRow(provider, 2, QStringLiteral("Base URL"),
                QStringLiteral("Include the API version path, but not /chat/completions."), baseUrl_);

  model_ = new QLineEdit(draft_.model, page);
  model_->setPlaceholderText(QStringLiteral("gpt-4o-mini"));
  model_->setFont(codeFont(12));
  styleField(model_);
  model_->setFont(codeFont(12));
  connect(model_, &QLineEdit::textChanged, this, [this](const QString &) { modelTouched_ = true; });
  addSettingRow(provider, 2, QStringLiteral("Model"), QString(), model_);

  apiKeyEdit_ = new QLineEdit(page);
  apiKeyEdit_->setEchoMode(QLineEdit::Password);
  apiKeyEdit_->setFont(codeFont(12));
  apiKeyEdit_->setPlaceholderText(
      apiKey_.isEmpty() ? QStringLiteral("sk-…") : QStringLiteral("•••••••••••• (stored)"));
  styleField(apiKeyEdit_);
  apiKeyEdit_->setFont(codeFont(12));
  connect(apiKeyEdit_, &QLineEdit::textChanged, this, [this](const QString &) {
    keyTouched_ = true;
    keyCleared_ = false;
    updateKeyState();
  });
  addSettingRow(provider, 2, QStringLiteral("API key"),
                QStringLiteral("A new key replaces the stored one."), keyFieldRow(apiKeyEdit_));

  auto *keyStatusHost = new QWidget(page);
  keyStatusHost->setFixedWidth(kFieldWidth);
  auto *keyStatusLayout = new QVBoxLayout(keyStatusHost);
  keyStatusLayout->setContentsMargins(0, 0, 0, 0);
  keyStatusLayout->setSpacing(4);
  keyStateLabel_ = new QLabel(keyStatusHost);
  keyStateLabel_->setFont(uiFont(10));
  keyStateLabel_->setWordWrap(true);
  keyStateLabel_->setProperty("role", QStringLiteral("muted"));
  keyStatusLayout->addWidget(keyStateLabel_);
  clearKeyButton_ = new QPushButton(QStringLiteral("Remove stored key"), keyStatusHost);
  clearKeyButton_->setFlat(true);
  clearKeyButton_->setCursor(Qt::PointingHandCursor);
  clearKeyButton_->setFont(uiFont(11));
  clearKeyButton_->setProperty("role", QStringLiteral("danger"));
  connect(clearKeyButton_, &QPushButton::clicked, this, [this] {
    keyCleared_ = true;
    keyTouched_ = false;
    apiKeyEdit_->clear();
    updateKeyState();
    updateDirtyState();
  });
  keyStatusLayout->addWidget(clearKeyButton_, 0, Qt::AlignLeft);
  addSettingRow(provider, 2, QStringLiteral("Stored key"), QString(), keyStatusHost);

  auto *testHost = new QWidget(page);
  testHost->setFixedWidth(kFieldWidth);
  auto *testLayout = new QVBoxLayout(testHost);
  testLayout->setContentsMargins(0, 0, 0, 0);
  testLayout->setSpacing(4);
  testButton_ = new QPushButton(testHost);
  testButton_->setCursor(Qt::PointingHandCursor);
  testButton_->setIcon(QIcon(iconPixmap(QStringLiteral("plug"), 13, theme().textSecondary,
                                        devicePixelRatioF())));
  testButton_->setText(QStringLiteral("Test connection"));
  testButton_->setFont(uiFont(12));
  connect(testButton_, &QPushButton::clicked, this, [this] {
    testButton_->setEnabled(false);
    testNoteLabel_->setText(QStringLiteral("Testing…"));
    const QString key = apiKeyEdit_->text().trimmed().isEmpty() ? apiKey_ : apiKeyEdit_->text().trimmed();
    emit testConnectionRequested(baseUrl_->text().trimmed(), key);
  });
  testLayout->addWidget(testButton_);
  testNoteLabel_ = mutedLabel(QStringLiteral("Checks the endpoint before saving."));
  testNoteLabel_->setParent(testHost);
  testNoteLabel_->setFont(uiFont(11));
  testLayout->addWidget(testNoteLabel_);
  addSettingRow(provider, 2, QStringLiteral("Test connection"), QString(), testHost);

  testResultLabel_ = new QLabel(page);
  testResultLabel_->setWordWrap(true);
  testResultLabel_->setFont(uiFont(11));
  testResultLabel_->setAutoFillBackground(true);
  testResultLabel_->setContentsMargins(12, 8, 12, 8);
  testResultLabel_->hide();
  provider->addWidget(testResultLabel_);

  chipsHost_ = new QWidget(page);
  auto *chipsOuter = new QVBoxLayout(chipsHost_);
  chipsOuter->setContentsMargins(12, 10, 8, 6);
  chipsOuter->setSpacing(7);
  auto *eyebrow = new QLabel(QStringLiteral("AVAILABLE AT ENDPOINT"), chipsHost_);
  eyebrow->setFont(uiFont(10, QFont::DemiBold));
  eyebrow->setProperty("role", QStringLiteral("muted"));
  chipsOuter->addWidget(eyebrow);
  auto *chipsFlowHost = new QWidget(chipsHost_);
  chipsLayout_ = new FlowLayout(chipsFlowHost, 0, 5, 5);
  QSizePolicy flowPolicy = chipsFlowHost->sizePolicy();
  flowPolicy.setHeightForWidth(true);
  chipsFlowHost->setSizePolicy(flowPolicy);
  chipsOuter->addWidget(chipsFlowHost);
  chipsHost_->hide();
  provider->addWidget(chipsHost_);

  // Agent engine -----------------------------------------------------------
  QVBoxLayout *engineSection = addSection(
      layout, QStringLiteral("Agent engine"),
      QStringLiteral("Choose the agent loop that runs your tasks."));
  activeEngine_ = draft_.agentEngine;
  auto *engineGrid = new QWidget(page);
  auto *engineLayout = new QGridLayout(engineGrid);
  engineLayout->setContentsMargins(12, 4, 8, 8);
  engineLayout->setHorizontalSpacing(8);
  engineLayout->setVerticalSpacing(8);
  engineLayout->setColumnStretch(0, 1);
  engineLayout->setColumnStretch(1, 1);
  struct EngineCard { QString id; QString icon; QString title; QString desc; };
  const QVector<EngineCard> engineCards{
      {QStringLiteral("claude"), QStringLiteral("claude"), QStringLiteral("Claude Agent"),
       QStringLiteral("Claude Agent SDK with subagents and sandboxing")},
      {QStringLiteral("opencode"), QStringLiteral("opencode"), QStringLiteral("OpenCode"),
       QStringLiteral("Drive the installed OpenCode CLI as the agent engine")},
      {QStringLiteral("antigravity"), QStringLiteral("antigravity"), QStringLiteral("Antigravity"),
       QStringLiteral("Drive the installed Antigravity CLI (agy) as the agent engine")},
      {QStringLiteral("cli"), QStringLiteral("terminal"), QStringLiteral("External CLI"),
       QStringLiteral("Run a custom agent command template in the project")},
  };
  auto cardButtons = std::make_shared<QHash<QString, EngineCardButton *>>();
  for (int i = 0; i < engineCards.size(); ++i) {
    const EngineCard &cardEntry = engineCards.at(i);
    auto *button = new EngineCardButton(cardEntry.icon, cardEntry.title, cardEntry.desc, engineGrid);
    button->cardActive = activeEngine_ == cardEntry.id;
    cardButtons->insert(cardEntry.id, button);
    engineLayout->addWidget(button, i / 2, i % 2);
    connect(button, &QAbstractButton::clicked, this, [this, cardEntry, cardButtons] {
      activeEngine_ = cardEntry.id;
      for (auto it = cardButtons->constBegin(); it != cardButtons->constEnd(); ++it) {
        it.value()->cardActive = it.key() == cardEntry.id;
        it.value()->update();
      }
      if (extrasHost_) extrasHost_->setVisible(cardEntry.id != QStringLiteral("local"));
      updateDirtyState();
    });
  }
  engineSection->addWidget(engineGrid);

  extrasHost_ = new QWidget(page);
  auto *extrasLayout = new QVBoxLayout(extrasHost_);
  extrasLayout->setContentsMargins(0, 0, 0, 0);
  extrasLayout->setSpacing(0);

  opencodeModel_ = new QLineEdit(draft_.opencodeModel, page);
  opencodeModel_->setPlaceholderText(QStringLiteral("opencode/big-pickle"));
  opencodeModel_->setFont(codeFont(12));
  styleField(opencodeModel_);
  opencodeModel_->setFont(codeFont(12));
  addSettingRow(extrasLayout, 2, QStringLiteral("OpenCode model"),
                QStringLiteral("Any model id printed by opencode models."), opencodeModel_);

  opencodeKeyEdit_ = new QLineEdit(page);
  opencodeKeyEdit_->setEchoMode(QLineEdit::Password);
  opencodeKeyEdit_->setFont(codeFont(12));
  opencodeKeyEdit_->setPlaceholderText(draft_.opencodeApiKey.isEmpty()
                                           ? QStringLiteral("opencode.ai/console key")
                                           : QStringLiteral("•••••••••••• (stored)"));
  styleField(opencodeKeyEdit_);
  opencodeKeyEdit_->setFont(codeFont(12));
  addSettingRow(extrasLayout, 2, QStringLiteral("OpenCode API key"),
                QStringLiteral("With a key, OpenCode runs hosted by LazyCode (ACP) so its tools, "
                               "permissions and goals come from this app. Without one, the installed "
                               "CLI runs its own loop and its free usage."),
                keyFieldRow(opencodeKeyEdit_));

  antigravityModel_ = new QLineEdit(draft_.antigravityModel, page);
  antigravityModel_->setPlaceholderText(QStringLiteral("gemini-4-hydrogen-high"));
  antigravityModel_->setFont(codeFont(12));
  styleField(antigravityModel_);
  antigravityModel_->setFont(codeFont(12));
  addSettingRow(extrasLayout, 2, QStringLiteral("Antigravity model"),
                QStringLiteral("Any model id printed by agy models."), antigravityModel_);

  claudeKeyEdit_ = new QLineEdit(page);
  claudeKeyEdit_->setEchoMode(QLineEdit::Password);
  claudeKeyEdit_->setFont(codeFont(12));
  claudeKeyEdit_->setPlaceholderText(draft_.claudeApiKey.isEmpty()
                                         ? QStringLiteral("sk-ant-…")
                                         : QStringLiteral("•••••••••••• (stored)"));
  styleField(claudeKeyEdit_);
  claudeKeyEdit_->setFont(codeFont(12));
  addSettingRow(extrasLayout, 2, QStringLiteral("Anthropic API key"), QString(),
                keyFieldRow(claudeKeyEdit_));

  claudeModel_ = new QLineEdit(draft_.claudeModel, page);
  claudeModel_->setPlaceholderText(QStringLiteral("claude-sonnet-4-5"));
  claudeModel_->setFont(codeFont(12));
  styleField(claudeModel_);
  claudeModel_->setFont(codeFont(12));
  addSettingRow(extrasLayout, 2, QStringLiteral("Claude model"), QString(), claudeModel_);

  claudePath_ = new QLineEdit(draft_.claudePath, page);
  claudePath_->setPlaceholderText(QStringLiteral("~/.local/bin/claude"));
  styleField(claudePath_);
  addSettingRow(extrasLayout, 2, QStringLiteral("Claude CLI path"),
                QStringLiteral("Leave empty to find the engine on PATH."), claudePath_);
  opencodePath_ = new QLineEdit(draft_.opencodePath, page);
  opencodePath_->setPlaceholderText(QStringLiteral("~/.opencode/bin/opencode"));
  styleField(opencodePath_);
  addSettingRow(extrasLayout, 2, QStringLiteral("OpenCode CLI path"),
                QStringLiteral("Leave empty to find the engine on PATH."), opencodePath_);
  {
    auto *ocStatusRow = new QWidget(page);
    auto *ocStatusLayout = new QVBoxLayout(ocStatusRow);
    ocStatusLayout->setContentsMargins(0, 0, 0, 0);
    ocStatusLayout->setSpacing(4);
    opencodeStatus_ = new QLabel(ocStatusRow);
    opencodeStatus_->setObjectName(QStringLiteral("opencodeStatus"));
    opencodeStatus_->setWordWrap(true);
    ocStatusLayout->addWidget(opencodeStatus_);
    auto *retry = new QPushButton(QStringLiteral("Retry detection"), ocStatusRow);
    retry->setObjectName(QStringLiteral("opencodeRetryButton"));
    ocStatusLayout->addWidget(retry, 0, Qt::AlignLeft);
    const auto refreshOc = [this] {
      if (!opencodeStatus_) return;
      const QString path = ExternalAgent::resolveExecutable(ExternalAgent::OpenCode,
                                                            opencodePath_ ? opencodePath_->text().trimmed() : QString());
      if (path.isEmpty()) {
        opencodeStatus_->setText(QStringLiteral(
            "OpenCode is not installed.\n"
            "Install: curl -fsSL https://opencode.ai/install | bash\n"
            "Or set the OpenCode CLI path above, then Retry."));
        return;
      }
      QProcess proc;
      proc.start(path, {QStringLiteral("--version")});
      proc.waitForFinished(1500);
      const QString version = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
      opencodeStatus_->setText(QStringLiteral("OpenCode found at %1%2")
                                   .arg(path, version.isEmpty() ? QString() : QStringLiteral(" · v") + version));
    };
    connect(retry, &QPushButton::clicked, this, refreshOc);
    connect(opencodePath_, &QLineEdit::textChanged, this, [refreshOc](const QString &) { refreshOc(); });
    refreshOc();
    addSettingRow(extrasLayout, 1, QStringLiteral("OpenCode setup"), QString(), ocStatusRow);
  }
  antigravityPath_ = new QLineEdit(draft_.antigravityPath, page);
  antigravityPath_->setPlaceholderText(QStringLiteral("~/.gemini/bin/agy"));
  styleField(antigravityPath_);
  addSettingRow(extrasLayout, 2, QStringLiteral("Antigravity CLI path"),
                QStringLiteral("Leave empty to find the engine on PATH."), antigravityPath_);

  cliCommand_ = new QLineEdit(draft_.cliEngineCommand, page);
  cliCommand_->setPlaceholderText(QStringLiteral("opencode run {prompt}"));
  styleField(cliCommand_);
  addSettingRow(extrasLayout, 2, QStringLiteral("Custom CLI command"),
                QStringLiteral("Used by the External CLI engine. Placeholders: {prompt}, "
                               "{workspace}, {model}; the prompt is shell-quoted. The command runs "
                               "in the project directory and its output streams into the task."),
                cliCommand_);

  acpHost_ = new SwitchButton(page);
  acpHost_->initChecked(draft_.acpHost);
  addSettingRow(extrasLayout, 2, QStringLiteral("Host CLI engines (ACP)"),
                QStringLiteral("Run agy and opencode (with or without an API key) as ACP agents so "
                               "file, terminal and permission actions go through this app."),
                acpHost_);
  extrasHost_->setVisible(activeEngine_ != QStringLiteral("local"));
  engineSection->addWidget(extrasHost_);

  // Generation -------------------------------------------------------------
  QVBoxLayout *generation = addSection(layout, QStringLiteral("Generation"),
                                       QStringLiteral("Controls for every request."));
  temperature_ = new QSlider(Qt::Horizontal, page);
  temperature_->setRange(0, 20);
  temperature_->setSingleStep(1);
  temperature_->setValue(int(std::round(draft_.temperature * 10)));
  auto *temperatureValue = new QLabel(QString::number(draft_.temperature, 'f', 1), page);
  temperatureValue->setFont(uiFont(11));
  temperatureValue->setProperty("role", QStringLiteral("muted"));
  connect(temperature_, &QSlider::valueChanged, temperatureValue, [temperatureValue](int value) {
    temperatureValue->setText(QString::number(value / 10.0, 'f', 1));
  });
  addSettingRow(generation, 2, QStringLiteral("Temperature"),
                QStringLiteral("Lower is focused, higher is more varied."),
                sliderHost(temperature_, temperatureValue));

  maxTokens_ = new QSpinBox(page);
  maxTokens_->setRange(128, 128000);
  maxTokens_->setSingleStep(128);
  maxTokens_->setValue(draft_.maxTokens);
  styleField(maxTokens_);
  addSettingRow(generation, 2, QStringLiteral("Max output tokens"), QString(), maxTokens_);

  enableTools_ = new SwitchButton(page);
  enableTools_->initChecked(draft_.enableTools);
  addSettingRow(generation, 2, QStringLiteral("Agent tools"),
                QStringLiteral("Let the model list, read, search, edit and run commands in this project."),
                enableTools_);

  systemPrompt_ = new QTextEdit(draft_.systemPrompt, page);
  systemPrompt_->setFixedHeight(90);
  systemPrompt_->setPlaceholderText(
      QStringLiteral("Project conventions, preferred libraries, response style…"));
  styleField(systemPrompt_);
  addSettingRow(generation, 2, QStringLiteral("Custom instructions"),
                QStringLiteral("Appended to the built-in agent instructions."), systemPrompt_);

  // Model pricing ----------------------------------------------------------
  QVBoxLayout *pricing = addSection(
      layout, QStringLiteral("Model pricing"),
      QStringLiteral("Built-in USD estimates cover common Claude, GPT/Codex, Gemini, Mistral "
                     "and DeepSeek models. Add a row to override a price or price another model; "
                     "provider-reported cost always wins."));
  auto *pricingBox = new QWidget(page);
  auto *pricingBoxLayout = new QVBoxLayout(pricingBox);
  pricingBoxLayout->setContentsMargins(12, 4, 8, 8);
  pricingBoxLayout->setSpacing(6);
  auto *pricingHeader = new QWidget(pricingBox);
  auto *pricingHeaderLayout = new QHBoxLayout(pricingHeader);
  pricingHeaderLayout->setContentsMargins(0, 0, 0, 0);
  pricingHeaderLayout->setSpacing(6);
  const auto pricingHeaderLabel = [pricingHeader](const QString &text, int width) {
    auto *label = new QLabel(text, pricingHeader);
    label->setFont(uiFont(10, QFont::DemiBold));
    label->setProperty("role", QStringLiteral("muted"));
    if (width > 0) label->setFixedWidth(width);
    return label;
  };
  pricingHeaderLayout->addWidget(pricingHeaderLabel(QStringLiteral("MODEL"), 0), 1);
  pricingHeaderLayout->addWidget(pricingHeaderLabel(QStringLiteral("INPUT $/1M"), 88));
  pricingHeaderLayout->addWidget(pricingHeaderLabel(QStringLiteral("OUTPUT $/1M"), 88));
  pricingHeaderLayout->addWidget(pricingHeaderLabel(QStringLiteral("CACHE $/1M"), 88));
  pricingHeaderLayout->addSpacing(70);
  pricingBoxLayout->addWidget(pricingHeader);
  pricingHost_ = new QWidget(pricingBox);
  pricingHost_->setObjectName(QStringLiteral("pricingRowsHost"));
  pricingLayout_ = new QVBoxLayout(pricingHost_);
  pricingLayout_->setContentsMargins(0, 0, 0, 0);
  pricingLayout_->setSpacing(6);
  pricingBoxLayout->addWidget(pricingHost_);
  auto *addPricing = new QPushButton(QStringLiteral("Add model price"), pricingBox);
  addPricing->setObjectName(QStringLiteral("pricingAddButton"));
  addPricing->setCursor(Qt::PointingHandCursor);
  addPricing->setFont(uiFont(12));
  connect(addPricing, &QPushButton::clicked, this, [this] {
    addPricingRow(QString(), 0.0, 0.0, 0.0);
    updateDirtyState();
  });
  pricingBoxLayout->addWidget(addPricing, 0, Qt::AlignLeft);
  pricing->addWidget(pricingBox);
  for (auto it = draft_.modelPricing.constBegin(); it != draft_.modelPricing.constEnd(); ++it) {
    const QJsonObject entry = it.value().toObject();
    addPricingRow(it.key(), entry.value(QStringLiteral("input")).toDouble(),
                  entry.value(QStringLiteral("output")).toDouble(),
                  entry.value(QStringLiteral("cache")).toDouble());
  }

  // Limits -----------------------------------------------------------------
  QVBoxLayout *limits = addSection(layout, QStringLiteral("Limits"),
                                   QStringLiteral("Hard guards for agent turns and goals."));
  maxToolRounds_ = new QSpinBox(page);
  maxToolRounds_->setRange(1, 5000);
  maxToolRounds_->setValue(draft_.maxToolRounds);
  styleField(maxToolRounds_);
  addSettingRow(limits, 2, QStringLiteral("Max tool rounds"),
                QStringLiteral("Safety cap on tool calls inside one turn."), maxToolRounds_);
  maxGoalRounds_ = new QSpinBox(page);
  maxGoalRounds_->setRange(1, 50);
  maxGoalRounds_->setValue(draft_.maxGoalRounds);
  styleField(maxGoalRounds_);
  addSettingRow(limits, 2, QStringLiteral("Max goal rounds"),
                QStringLiteral("Automatic continuation rounds for a goal."), maxGoalRounds_);
  goalBlockedAfter_ = new QSpinBox(page);
  goalBlockedAfter_->setRange(1, 50);
  goalBlockedAfter_->setValue(draft_.goalBlockedAfterRounds);
  styleField(goalBlockedAfter_);
  addSettingRow(limits, 2, QStringLiteral("Goal blocked after rounds"),
                QStringLiteral("Rounds a blocker must persist before 'blocked' is accepted."),
                goalBlockedAfter_);

  updateKeyState();
  layout->addStretch(1);
  return page;
}

void SettingsDialog::updateKeyState()
{
  const bool hasStoredKey = !apiKey_.isEmpty();
  if (!keyStateLabel_) return;
  if (keyCleared_) {
    keyStateLabel_->setText(QStringLiteral("The stored key will be removed when you save."));
  } else if (keyTouched_ && apiKeyEdit_ && !apiKeyEdit_->text().trimmed().isEmpty()) {
    keyStateLabel_->setText(hasStoredKey ? QStringLiteral("A new key will replace the stored key.")
                                          : QStringLiteral("A key will be stored when you save."));
  } else if (hasStoredKey) {
    keyStateLabel_->setText(SecretStore::vaultUnlocked(paths::secretsFile())
                                ? QStringLiteral("A key is stored in the encrypted app keychain.")
                                : QStringLiteral("A key is stored in plain text (no app keychain yet)."));
  } else {
    keyStateLabel_->setText(QStringLiteral("No API key stored yet."));
  }
  if (clearKeyButton_) clearKeyButton_->setVisible(hasStoredKey);
}

void SettingsDialog::setTestResult(bool ok, const QStringList &models, const QString &message)
{
  if (testButton_) testButton_->setEnabled(true);
  if (testNoteLabel_) testNoteLabel_->setText(QStringLiteral("Checks the endpoint before saving."));
  if (testResultLabel_) {
    testResultLabel_->setProperty("ok", ok);
    testResultLabel_->setText(message);
    QPalette palette = testResultLabel_->palette();
    palette.setColor(QPalette::WindowText, ok ? theme().success : theme().danger);
    palette.setColor(QPalette::Window, ok ? theme().successSoft : theme().dangerSoft);
    palette.setColor(QPalette::Base, ok ? theme().successSoft : theme().dangerSoft);
    testResultLabel_->setPalette(palette);
    testResultLabel_->setVisible(true);
  }
  if (chipsHost_ && chipsLayout_) {
    while (QLayoutItem *item = chipsLayout_->takeAt(0)) {
      if (QWidget *widget = item->widget()) widget->deleteLater();
      delete item;
    }
    int added = 0;
    for (const QString &model : models) {
      if (added++ >= 24) break;
      auto *chip = new ChipButton(model, chipsHost_);
      connect(chip, &QAbstractButton::clicked, this, [this, model] {
        model_->setText(model);
        modelTouched_ = true;
      });
      chipsLayout_->addWidget(chip);
    }
    chipsHost_->setVisible(!models.isEmpty());
  }
}

QWidget *SettingsDialog::buildAgentsPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("Agents")));
  layout->addSpacing(4);
  layout->addWidget(subtitleLabel(QStringLiteral("Swarm roles and delegation workers.")));

  QVBoxLayout *delegation = addSection(
      layout, QStringLiteral("Delegation"),
      QStringLiteral("Subagent and swarm limits. Every worker has its own context and budget."));

  subagents_ = new SwitchButton(page);
  subagents_->initChecked(draft_.subagents);
  addSettingRow(delegation, 3, QStringLiteral("Subagents"),
                QStringLiteral("Let the agent delegate exploration and review to specialized subagents."),
                subagents_);

  swarmEnabled_ = new SwitchButton(page);
  swarmEnabled_->initChecked(draft_.swarmEnabled);
  addSettingRow(delegation, 3, QStringLiteral("Agent swarm"),
                QStringLiteral("Let the agent fan independent subtasks out to several role-based "
                               "workers in parallel. Each worker has its own context and budget; "
                               "off by default."),
                swarmEnabled_);

  subagentDepth_ = new QSpinBox(page);
  subagentDepth_->setRange(0, 5);
  subagentDepth_->setValue(draft_.subagentDepth);
  styleField(subagentDepth_);
  addSettingRow(delegation, 3, QStringLiteral("Subagent depth"),
                QStringLiteral("Max delegation depth (0 = subagents cannot delegate further)."),
                subagentDepth_);

  subagentMaxLive_ = new QSpinBox(page);
  subagentMaxLive_->setRange(1, 64);
  subagentMaxLive_->setValue(draft_.maxLiveSubagents);
  styleField(subagentMaxLive_);
  addSettingRow(delegation, 3, QStringLiteral("Max concurrent children"),
                QStringLiteral("Live Agent-tool children per task tree."), subagentMaxLive_);

  subagentMaxTurns_ = new QSpinBox(page);
  subagentMaxTurns_->setRange(1, 500);
  subagentMaxTurns_->setValue(draft_.subagentMaxTurns);
  styleField(subagentMaxTurns_);
  addSettingRow(delegation, 3, QStringLiteral("Child turn limit"),
                QStringLiteral("Default tool-round cap per child when a definition sets none."),
                subagentMaxTurns_);

  swarmConcurrent_ = new QSpinBox(page);
  swarmConcurrent_->setRange(1, 16);
  swarmConcurrent_->setValue(draft_.swarmMaxConcurrent);
  styleField(swarmConcurrent_);
  addSettingRow(delegation, 3, QStringLiteral("Swarm concurrent"),
                QStringLiteral("Workers running at once (hard cap 16)."), swarmConcurrent_);

  swarmDepth_ = new QSpinBox(page);
  swarmDepth_->setRange(0, 3);
  swarmDepth_->setValue(draft_.swarmMaxDepth);
  styleField(swarmDepth_);
  addSettingRow(delegation, 3, QStringLiteral("Swarm depth"),
                QStringLiteral("Delegation depth (1 = workers cannot spawn)."), swarmDepth_);

  swarmBudget_ = new QSpinBox(page);
  swarmBudget_->setRange(1000, 100000000);
  swarmBudget_->setSingleStep(10000);
  swarmBudget_->setValue(draft_.swarmTokenBudget);
  styleField(swarmBudget_);
  addSettingRow(delegation, 3, QStringLiteral("Swarm token budget"),
                QStringLiteral("Input+output tokens per root task."), swarmBudget_);

  swarmTimeout_ = new QSpinBox(page);
  swarmTimeout_->setRange(1, 86400);
  swarmTimeout_->setValue(draft_.swarmWorkerTimeoutSec);
  styleField(swarmTimeout_);
  addSettingRow(delegation, 3, QStringLiteral("Worker timeout (s)"),
                QStringLiteral("A worker past this is cancelled with a partial result."),
                swarmTimeout_);

  QVBoxLayout *rolesSection = addSection(
      layout, QStringLiteral("Roles"),
      QStringLiteral("Roles are markdown files with frontmatter (name, description, tools, model, "
                     "max_turns, max_tokens, can_write, can_spawn). Project roles override user "
                     "roles, which override the built-ins. Changes apply to the next spawned worker."));

  auto *host = new QWidget(page);
  auto *hostLayout = new QHBoxLayout(host);
  hostLayout->setContentsMargins(12, 6, 8, 8);
  hostLayout->setSpacing(10);
  rolesList_ = new QListWidget(host);
  rolesList_->setObjectName(QStringLiteral("settingsRolesList"));
  rolesList_->setFixedWidth(220);
  rolesList_->setMinimumHeight(300);
  rolesList_->setFont(uiFont(11));
  roleEditor_ = new QPlainTextEdit(host);
  roleEditor_->setFont(codeFont(12));
  roleEditor_->setPlaceholderText(QStringLiteral("Select a role to edit its markdown."));
  roleEditor_->setMinimumHeight(300);
  styleField(roleEditor_);
  hostLayout->addWidget(rolesList_, 0);
  hostLayout->addWidget(roleEditor_, 1);
  rolesSection->addWidget(host);

  rolePathLabel_ = new QLabel(page);
  rolePathLabel_->setFont(uiFont(10));
  rolePathLabel_->setProperty("role", QStringLiteral("muted"));
  rolePathLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  rolePathLabel_->setContentsMargins(12, 4, 8, 4);
  rolesSection->addWidget(rolePathLabel_);

  auto *buttons = new QWidget(page);
  auto *buttonLayout = new QHBoxLayout(buttons);
  buttonLayout->setContentsMargins(12, 4, 8, 8);
  buttonLayout->setSpacing(6);
  auto *newRole = new QPushButton(QStringLiteral("New role"), buttons);
  auto *openFolder = new QPushButton(QStringLiteral("Open folder"), buttons);
  roleSave_ = new QPushButton(QStringLiteral("Save role"), buttons);
  roleDelete_ = new QPushButton(QStringLiteral("Delete role"), buttons);
  roleDelete_->setProperty("role", QStringLiteral("danger"));
  buttonLayout->addWidget(newRole);
  buttonLayout->addWidget(openFolder);
  buttonLayout->addStretch(1);
  buttonLayout->addWidget(roleDelete_);
  buttonLayout->addWidget(roleSave_);
  rolesSection->addWidget(buttons);

  connect(rolesList_, &QListWidget::currentItemChanged, this,
          [this](QListWidgetItem *current, QListWidgetItem *) {
            currentRolePath_ = current ? current->data(Qt::UserRole).toString() : QString();
            const QString builtin = current ? current->data(Qt::UserRole + 1).toString() : QString();
            const bool hasRole = !currentRolePath_.isEmpty();
            roleSave_->setEnabled(hasRole);
            roleDelete_->setEnabled(hasRole);
            roleEditor_->setReadOnly(!hasRole);
            if (!hasRole) {
              roleEditor_->setPlainText(builtin);
              rolePathLabel_->setText(builtin.isEmpty()
                  ? QStringLiteral("No role files yet.")
                  : QStringLiteral("Built-in definition (read-only). Create a project role with the same name to override it."));
              return;
            }
            QFile file(currentRolePath_);
            if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
              roleEditor_->setPlainText(QString::fromUtf8(file.readAll()));
            }
            rolePathLabel_->setText(currentRolePath_);
          });
  connect(roleSave_, &QPushButton::clicked, this, [this] {
    if (currentRolePath_.isEmpty()) return;
    QSaveFile file(currentRolePath_);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
      emit toastRequested(QStringLiteral("Could not write the role file"), true);
      return;
    }
    file.write(roleEditor_->toPlainText().toUtf8());
    if (!file.commit()) {
      emit toastRequested(QStringLiteral("Could not save the role file"), true);
      return;
    }
    emit rolesChanged();
    emit toastRequested(QStringLiteral("Role saved"), false);
  });
  connect(roleDelete_, &QPushButton::clicked, this, [this] {
    if (currentRolePath_.isEmpty()) return;
    if (!glassConfirm(this, QStringLiteral("Delete role"),
                      QStringLiteral("Delete %1?").arg(QFileInfo(currentRolePath_).fileName()),
                      QStringLiteral("Delete"), true)) {
      return;
    }
    QFile::remove(currentRolePath_);
    currentRolePath_.clear();
    emit rolesChanged();
    refreshRoles();
  });
  connect(newRole, &QPushButton::clicked, this, [this] {
    bool accepted = false;
    const QString name = glassGetText(this, QStringLiteral("New role"),
                                      QStringLiteral("Role name (letters, digits, - or _)"),
                                      QString(), &accepted)
                             .trimmed();
    if (!accepted || name.isEmpty()) return;
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_-]+$"));
    if (!valid.match(name).hasMatch()) {
      emit toastRequested(QStringLiteral("Invalid role name"), true);
      return;
    }
    const QString directory = workspaceRoot_.isEmpty()
        ? QDir(paths::userDataDir()).filePath(QStringLiteral("agents"))
        : QDir(workspaceRoot_).filePath(QStringLiteral(".lazycoder/agents"));
    QDir().mkpath(directory);
    const QString path = QDir(directory).filePath(name + QStringLiteral(".md"));
    if (QFileInfo::exists(path)) {
      emit toastRequested(QStringLiteral("That role file already exists"), true);
      return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
      emit toastRequested(QStringLiteral("Could not create the role file"), true);
      return;
    }
    file.write(QStringLiteral(
                   "---\nname: %1\ndescription: %1 worker\ntools: [list_files, read_file, "
                   "search_files, glob_files]\nmodel:\nmax_turns: 15\nmax_tokens: 60000\n"
                   "can_write: false\ncan_spawn: false\n---\n"
                   "You are a %1 specialist. Complete the delegated task and return a compact "
                   "result with file paths as evidence.\n")
                   .arg(name)
                   .toUtf8());
    file.close();
    emit rolesChanged();
    refreshRoles();
    for (int row = 0; row < rolesList_->count(); ++row) {
      if (rolesList_->item(row)->data(Qt::UserRole).toString() == path) {
        rolesList_->setCurrentRow(row);
        break;
      }
    }
  });
  connect(openFolder, &QPushButton::clicked, this, [this] {
    const QString directory = workspaceRoot_.isEmpty()
        ? QDir(paths::userDataDir()).filePath(QStringLiteral("agents"))
        : QDir(workspaceRoot_).filePath(QStringLiteral(".lazycoder/agents"));
    QDir().mkpath(directory);
    QDesktopServices::openUrl(QUrl::fromLocalFile(directory));
  });

  QVBoxLayout *named = addSection(
      layout, QStringLiteral("Named agents"),
      QStringLiteral("Reusable agents for background and scheduled tasks. Each has its own "
                     "instructions, allowed tools, time limit and spending limit."));
  namedAgentsHost_ = new QWidget(page);
  namedAgentsLayout_ = new QVBoxLayout(namedAgentsHost_);
  namedAgentsLayout_->setContentsMargins(12, 4, 8, 8);
  namedAgentsLayout_->setSpacing(6);
  namedAgentsLayout_->addWidget(mutedLabel(QStringLiteral("No named agents yet.")));
  named->addWidget(namedAgentsHost_);

  const auto namedLabel = [this, page](const QString &text) {
    auto *label = new QLabel(text, page);
    label->setFont(uiFont(11, QFont::DemiBold));
    return label;
  };
  named->addWidget(namedLabel(QStringLiteral("Name")));
  namedAgentName_ = new QLineEdit(page);
  namedAgentName_->setPlaceholderText(QStringLiteral("Reviewer"));
  styleField(namedAgentName_);
  named->addWidget(namedAgentName_);
  named->addWidget(namedLabel(QStringLiteral("Instructions")));
  namedAgentInstructions_ = new QTextEdit(page);
  namedAgentInstructions_->setPlaceholderText(QStringLiteral("Review open changes and report risks."));
  namedAgentInstructions_->setFixedHeight(70);
  styleField(namedAgentInstructions_);
  named->addWidget(namedAgentInstructions_);
  named->addWidget(namedLabel(QStringLiteral("Model")));
  namedAgentModel_ = new QLineEdit(page);
  namedAgentModel_->setPlaceholderText(QStringLiteral("Leave empty to inherit your current model"));
  styleField(namedAgentModel_);
  named->addWidget(namedAgentModel_);
  named->addWidget(namedLabel(QStringLiteral("Allowed tools")));
  namedAgentTools_ = new QLineEdit(page);
  namedAgentTools_->setPlaceholderText(QStringLiteral("read, write, commands — empty = all"));
  styleField(namedAgentTools_);
  named->addWidget(namedAgentTools_);
  named->addWidget(namedLabel(QStringLiteral("Time limit (seconds)")));
  namedAgentTime_ = new QLineEdit(page);
  namedAgentTime_->setPlaceholderText(QStringLiteral("0 = no limit"));
  styleField(namedAgentTime_);
  named->addWidget(namedAgentTime_);
  named->addWidget(namedLabel(QStringLiteral("Spending limit (USD)")));
  namedAgentCost_ = new QLineEdit(page);
  namedAgentCost_->setPlaceholderText(QStringLiteral("0 = no limit"));
  styleField(namedAgentCost_);
  named->addWidget(namedAgentCost_);
  auto *saveNamed = new QPushButton(QStringLiteral("Save named agent"), page);
  saveNamed->setObjectName(QStringLiteral("namedAgentSave"));
  saveNamed->setCursor(Qt::PointingHandCursor);
  connect(saveNamed, &QPushButton::clicked, this, [this] {
    if (!service_ || !service_->isConnected()) {
      emit toastRequested(QStringLiteral("The background service is offline"), true);
      return;
    }
    if (namedAgentName_->text().trimmed().isEmpty()) {
      emit toastRequested(QStringLiteral("Give the agent a name"), true);
      return;
    }
    service_->request(
        QStringLiteral("agent_save"),
        QJsonObject{{QStringLiteral("name"), namedAgentName_->text().trimmed()},
                    {QStringLiteral("instructions"), namedAgentInstructions_->toPlainText()},
                    {QStringLiteral("model"), namedAgentModel_->text().trimmed()},
                    {QStringLiteral("tools"), namedAgentTools_->text().trimmed()},
                    {QStringLiteral("time_limit_sec"), namedAgentTime_->text().trimmed().toInt()},
                    {QStringLiteral("cost_limit_usd"), namedAgentCost_->text().trimmed().toDouble()}},
        [this](bool ok, const QJsonObject &reply) {
          if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
            emit toastRequested(QStringLiteral("Could not save the named agent"), true);
            return;
          }
          emit toastRequested(QStringLiteral("Named agent saved"), false);
          if (namedAgentName_) namedAgentName_->clear();
          if (namedAgentInstructions_) namedAgentInstructions_->clear();
          if (namedAgentModel_) namedAgentModel_->clear();
          if (namedAgentTools_) namedAgentTools_->clear();
          if (namedAgentTime_) namedAgentTime_->clear();
          if (namedAgentCost_) namedAgentCost_->clear();
          refreshNamedAgents();
        });
  });
  named->addWidget(saveNamed, 0, Qt::AlignLeft);
  QTimer::singleShot(0, this, [this] { refreshNamedAgents(); });

  refreshRoles();
  layout->addStretch(1);
  return page;
}

void SettingsDialog::refreshNamedAgents()
{
  if (!service_ || !service_->isConnected()) return;
  service_->request(QStringLiteral("agent_list"), {}, [this](bool ok, const QJsonObject &reply) {
    if (!ok || !reply.value(QStringLiteral("ok")).toBool()) return;
    rebuildNamedAgents(reply.value(QStringLiteral("result")).toObject()
                           .value(QStringLiteral("agents")).toArray());
  });
}

void SettingsDialog::rebuildNamedAgents(const QJsonArray &agents)
{
  if (!namedAgentsLayout_) return;
  while (QLayoutItem *item = namedAgentsLayout_->takeAt(0)) {
    if (item->widget()) item->widget()->deleteLater();
    delete item;
  }
  if (agents.isEmpty()) {
    namedAgentsLayout_->addWidget(mutedLabel(QStringLiteral("No named agents yet.")));
    return;
  }
  for (const QJsonValue &value : agents) {
    const QJsonObject agent = value.toObject();
    auto *row = new QWidget(namedAgentsHost_);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    const QString tools = agent.value(QStringLiteral("tools")).toString();
    auto *label = new QLabel(QStringLiteral("%1%2")
                                 .arg(agent.value(QStringLiteral("name")).toString(),
                                      tools.isEmpty() ? QString() : QStringLiteral(" · tools: ") + tools),
                             row);
    label->setFont(uiFont(12));
    rowLayout->addWidget(label, 1);
    auto *remove = new QPushButton(QStringLiteral("Delete"), row);
    remove->setCursor(Qt::PointingHandCursor);
    const QString id = agent.value(QStringLiteral("id")).toString();
    connect(remove, &QPushButton::clicked, this, [this, id] {
      if (!service_ || !service_->isConnected()) return;
      service_->request(QStringLiteral("agent_delete"), QJsonObject{{QStringLiteral("id"), id}},
                        [this](bool, const QJsonObject &) { refreshNamedAgents(); });
    });
    rowLayout->addWidget(remove);
    namedAgentsLayout_->addWidget(row);
  }
}

void SettingsDialog::refreshRoles()
{
  if (!rolesList_) return;
  const QString previous = currentRolePath_;
  QSignalBlocker blocker(rolesList_);
  rolesList_->clear();
  QSet<QString> seen;
  QSet<QString> fileNames;
  const auto addDirectory = [this, &seen, &fileNames](const QString &directory, const QString &scope) {
    const QFileInfoList files =
        QDir(directory).entryInfoList({QStringLiteral("*.md")}, QDir::Files, QDir::Name);
    for (const QFileInfo &info : files) {
      const QString path = info.absoluteFilePath();
      if (seen.contains(path)) continue;
      seen.insert(path);
      fileNames.insert(info.completeBaseName());
      auto *item = new QListWidgetItem(
          QStringLiteral("%1  ·  %2").arg(info.completeBaseName(), scope), rolesList_);
      item->setData(Qt::UserRole, path);
      item->setToolTip(path);
    }
  };
  if (!workspaceRoot_.isEmpty()) {
    addDirectory(QDir(workspaceRoot_).filePath(QStringLiteral(".lazycoder/agents")),
                 QStringLiteral("project"));
    addDirectory(QDir(workspaceRoot_).filePath(QStringLiteral(".harness/agents")),
                 QStringLiteral("project"));
  }
  addDirectory(QDir(paths::userDataDir()).filePath(QStringLiteral("agents")), QStringLiteral("user"));
  addDirectory(QDir::homePath() + QStringLiteral("/.lazycoder/agents"), QStringLiteral("user"));
  addDirectory(QDir::homePath() + QStringLiteral("/.harness/agents"), QStringLiteral("user"));
  // Built-ins not overridden by a file are listed read-only.
  const RoleRegistry builtins;
  for (const AgentRole &role : builtins.roles()) {
    if (fileNames.contains(role.name)) continue;
    auto *item = new QListWidgetItem(
        QStringLiteral("%1  ·  built-in").arg(role.name), rolesList_);
    item->setData(Qt::UserRole, QString());
    const QString markdown = QStringLiteral("---\nname: %1\ndescription: %2\ntools: [%3]\n"
                                            "model: %4\nmax_turns: %5\ncan_write: %6\n"
                                            "can_spawn: %7\n---\n%8\n")
        .arg(role.name, role.description, role.allowedTools.join(QStringLiteral(", ")),
             role.model.isEmpty() ? QStringLiteral("inherit") : role.model)
        .arg(role.maxTurns > 0 ? role.maxTurns : 30)
        .arg(role.canWrite ? QStringLiteral("true") : QStringLiteral("false"),
             role.canSpawn ? QStringLiteral("true") : QStringLiteral("false"), role.systemPrompt);
    item->setData(Qt::UserRole + 1, markdown);
    item->setToolTip(role.description);
  }

  int selectRow = -1;
  if (!previous.isEmpty()) {
    for (int row = 0; row < rolesList_->count(); ++row) {
      if (rolesList_->item(row)->data(Qt::UserRole).toString() == previous) {
        selectRow = row;
        break;
      }
    }
  }
  if (selectRow < 0 && rolesList_->count() > 0) selectRow = 0;
  if (selectRow >= 0) {
    rolesList_->setCurrentRow(selectRow);
    // setCurrentRow was inside the signal blocker: load the editor explicitly.
    QListWidgetItem *item = rolesList_->item(selectRow);
    currentRolePath_ = item->data(Qt::UserRole).toString();
    const QString builtin = item->data(Qt::UserRole + 1).toString();
    const bool hasRole = !currentRolePath_.isEmpty();
    if (roleSave_) roleSave_->setEnabled(hasRole);
    if (roleDelete_) roleDelete_->setEnabled(hasRole);
    if (roleEditor_) {
      roleEditor_->setReadOnly(!hasRole);
      if (hasRole) {
        QFile file(currentRolePath_);
        if (file.open(QIODevice::ReadOnly | QIODevice::Text))
          roleEditor_->setPlainText(QString::fromUtf8(file.readAll()));
        if (rolePathLabel_) rolePathLabel_->setText(currentRolePath_);
      } else {
        roleEditor_->setPlainText(builtin);
        if (rolePathLabel_) {
          rolePathLabel_->setText(builtin.isEmpty()
              ? QStringLiteral("No role files yet.")
              : QStringLiteral("Built-in definition (read-only). Create a project role with "
                               "the same name to override it."));
        }
      }
    }
  } else {
    if (roleSave_) roleSave_->setEnabled(false);
    if (roleDelete_) roleDelete_->setEnabled(false);
    if (roleEditor_) {
      roleEditor_->clear();
      roleEditor_->setReadOnly(true);
    }
    if (rolePathLabel_) rolePathLabel_->setText(QStringLiteral("No role files yet."));
  }
}

QWidget *SettingsDialog::buildMcpPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("MCP servers")));
  layout->addSpacing(4);
  layout->addWidget(subtitleLabel(QStringLiteral("Extra tools the agent can call. Browse the "
                                                  "signed catalog or manage installed servers.")));

  mcpModeSwitcher_ = new McpModeSegmentedControl(
      {QStringLiteral("Installed"), QStringLiteral("Discover")}, page);
  mcpModeSwitcher_->setProperty("mcpModeSwitcher", true);
  layout->addSpacing(10);
  layout->addWidget(mcpModeSwitcher_, 0, Qt::AlignLeft);

  mcpInstalledPane_ = new QWidget(page);
  mcpInstalledPane_->setObjectName(QStringLiteral("mcpInstalledPane"));
  auto *installedLayout = new QVBoxLayout(mcpInstalledPane_);
  installedLayout->setContentsMargins(0, 0, 0, 0);
  installedLayout->setSpacing(0);
  layout->addWidget(mcpInstalledPane_);

  QVBoxLayout *section = addSection(
      installedLayout, QStringLiteral("Servers"),
      QStringLiteral("JSON object of servers: {\"name\": {\"command\": \"npx\", "
                     "\"args\": [...], \"env\": {...}}} for stdio, or {\"name\": "
                     "{\"url\": \"https://.../mcp\", \"headers\": {...}}} for Streamable HTTP. "
                     "Add \"transport\": \"sse\" for legacy HTTP+SSE servers, or "
                     "\"transport\": \"http+sse\" for streaming. Changes apply when you save."));

  mcpListHost_ = new QWidget(page);
  mcpListHost_->setObjectName(QStringLiteral("mcpServerList"));
  mcpListLayout_ = new QVBoxLayout(mcpListHost_);
  mcpListLayout_->setContentsMargins(0, 0, 0, 0);
  mcpListLayout_->setSpacing(0);
  section->addWidget(mcpListHost_);

  addServerButton_ = new QPushButton(QStringLiteral("Add server"), page);
  addServerButton_->setObjectName(QStringLiteral("addServer"));
  addServerButton_->setCursor(Qt::PointingHandCursor);
  connect(addServerButton_, &QPushButton::clicked, this, [this] { openAddServer(); });
  addSettingRow(section, 4, QStringLiteral("Add a server"),
                QStringLiteral("New servers connect as soon as you save."), addServerButton_);

  auto *importButtons = new QWidget(page);
  auto *importLayout = new QHBoxLayout(importButtons);
  importLayout->setContentsMargins(0, 0, 0, 0);
  importLayout->setSpacing(8);
  auto *importMbpbButton = new QPushButton(QStringLiteral("Import .mcpb"), importButtons);
  importMbpbButton->setObjectName(QStringLiteral("importMcpb"));
  importMbpbButton->setCursor(Qt::PointingHandCursor);
  auto *importClaudeButton =
      new QPushButton(QStringLiteral("Import Claude Desktop config"), importButtons);
  importClaudeButton->setObjectName(QStringLiteral("importClaudeConfig"));
  importClaudeButton->setCursor(Qt::PointingHandCursor);
  importLayout->addWidget(importMbpbButton);
  importLayout->addWidget(importClaudeButton);
  addSettingRow(section, 3, QStringLiteral("Import"),
                QStringLiteral("Load servers from a .mcpb bundle or a Claude Desktop "
                               "claude_desktop_config.json. Existing server names are kept."),
                importButtons);
  const auto applyImport = [this](const McpImportResult &result, const QString &label) {
    if (!result.ok) {
      if (mcpError_) {
        mcpError_->setText(result.error.isEmpty() ? QStringLiteral("Import failed.")
                                                  : result.error);
        mcpError_->show();
      }
      emit toastRequested(QStringLiteral("Import failed"), true);
      return;
    }
    QJsonObject current;
    QString problem;
    if (!parseMcpObject(&current, &problem)) {
      updateMcpValidation();
      return;
    }
    QStringList skipped;
    const QJsonObject merged = mergeImportedServers(current, result.servers, &skipped);
    mcp_->setPlainText(QString::fromUtf8(QJsonDocument(merged).toJson(QJsonDocument::Indented)));
    QStringList notes = result.warnings;
    notes << skipped;
    if (!notes.isEmpty() && mcpError_) {
      mcpError_->setText(notes.join(QLatin1Char('\n')));
      mcpError_->show();
    }
    emit toastRequested(QStringLiteral("Imported %1 server(s) from %2")
                            .arg(result.servers.size())
                            .arg(label),
                        false);
  };
  connect(importMbpbButton, &QPushButton::clicked, this, [this, applyImport] {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Import MCP bundle"), QString(),
        QStringLiteral("MCP bundles (*.mcpb);;All files (*)"));
    if (path.isEmpty()) return;
    applyImport(importMcpbBundle(path), QStringLiteral(".mcpb"));
  });
  connect(importClaudeButton, &QPushButton::clicked, this, [this, applyImport] {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Import Claude Desktop MCP configuration"), QString(),
        QStringLiteral("JSON files (*.json);;All files (*)"));
    if (path.isEmpty()) return;
    applyImport(parseClaudeDesktopConfigFile(path), QStringLiteral("Claude Desktop"));
  });

  auto *browserButtons = new QWidget(page);
  auto *browserLayout = new QHBoxLayout(browserButtons);
  browserLayout->setContentsMargins(0, 0, 0, 0);
  browserLayout->setSpacing(8);
  auto *playwrightButton = new QPushButton(QStringLiteral("Add Playwright MCP"), browserButtons);
  playwrightButton->setObjectName(QStringLiteral("addPlaywrightMcp"));
  playwrightButton->setCursor(Qt::PointingHandCursor);
  auto *chromeButton = new QPushButton(QStringLiteral("Add Chrome DevTools MCP"), browserButtons);
  chromeButton->setObjectName(QStringLiteral("addChromeDevtoolsMcp"));
  chromeButton->setCursor(Qt::PointingHandCursor);
  browserLayout->addWidget(playwrightButton);
  browserLayout->addWidget(chromeButton);
  addSettingRow(section, 3, QStringLiteral("External browser automation (opt-in)"),
                QStringLiteral("Adds an npx-based MCP server with a pinned version. Requires Node.js "
                               "and network access on first run. The external server launches its own "
                               "browser and its own permission controls apply."),
                browserButtons);
  const auto addBrowserServer = [this](const QString &name, const QStringList &args) {
    QJsonObject current;
    QString problem;
    if (!parseMcpObject(&current, &problem)) {
      updateMcpValidation();
      return;
    }
    if (current.contains(name)) {
      if (mcpError_) {
        mcpError_->setText(QStringLiteral("A server named \"%1\" already exists.").arg(name));
        mcpError_->show();
      }
      return;
    }
    if (QStandardPaths::findExecutable(QStringLiteral("node")).isEmpty()
        || QStandardPaths::findExecutable(QStringLiteral("npx")).isEmpty()) {
      if (mcpError_) {
        mcpError_->setText(QStringLiteral("Node.js (node and npx) is required for %1.").arg(name));
        mcpError_->show();
      }
      return;
    }
    current.insert(name, QJsonObject{{QStringLiteral("command"), QStringLiteral("npx")},
                                     {QStringLiteral("args"), QJsonArray::fromStringList(args)}});
    if (mcp_) {
      mcp_->setPlainText(QString::fromUtf8(
          QJsonDocument(current).toJson(QJsonDocument::Indented)));
    }
  };
  connect(playwrightButton, &QPushButton::clicked, this, [addBrowserServer] {
    addBrowserServer(QStringLiteral("playwright"),
                     {QStringLiteral("-y"),
                      QStringLiteral("@playwright/mcp@%1").arg(QString::fromLatin1(kPlaywrightMcpVersion))});
  });
  connect(chromeButton, &QPushButton::clicked, this, [addBrowserServer] {
    addBrowserServer(QStringLiteral("chrome-devtools"),
                     {QStringLiteral("-y"),
                      QStringLiteral("chrome-devtools-mcp@%1").arg(QString::fromLatin1(kChromeDevtoolsMcpVersion))});
  });

  mcpJsonToggle_ = new QPushButton(QStringLiteral("Edit as JSON"), page);
  mcpJsonToggle_->setCheckable(true);
  mcpJsonToggle_->setProperty("ignoreDirty", true);
  mcpJsonToggle_->setCursor(Qt::PointingHandCursor);
  addSettingRow(section, 4, QStringLiteral("JSON configuration"),
                QStringLiteral("Edit the raw server map. Changes are applied when you save."),
                mcpJsonToggle_);

  mcpJsonContainer_ = new QWidget(page);
  auto *jsonLayout = new QVBoxLayout(mcpJsonContainer_);
  jsonLayout->setContentsMargins(0, 0, 0, 0);
  jsonLayout->setSpacing(0);
  mcp_ = new QTextEdit(mcpJsonContainer_);
  mcp_->setObjectName(QStringLiteral("mcpJsonEditor"));
  mcp_->setFont(codeFont(11));
  mcp_->setFixedHeight(180);
  styleField(mcp_);
  mcp_->setPlainText(QString::fromUtf8(
      QJsonDocument(draft_.mcpServers).toJson(QJsonDocument::Indented)));
  addSettingRow(jsonLayout, 4, QStringLiteral("Server JSON"),
                QStringLiteral("Changes apply when you save."), mcp_);
  mcpJsonContainer_->hide();
  section->addWidget(mcpJsonContainer_);

  mcpError_ = errorLabel();
  mcpError_->setObjectName(QStringLiteral("mcpJsonError"));
  mcpError_->setContentsMargins(12, 4, 8, 8);
  mcpError_->hide();
  section->addWidget(mcpError_);

  connect(mcpJsonToggle_, &QPushButton::toggled, this, [this](bool open) {
    if (mcpJsonContainer_) mcpJsonContainer_->setVisible(open);
    if (mcpJsonToggle_) mcpJsonToggle_->setText(open ? QStringLiteral("Hide JSON")
                                                    : QStringLiteral("Edit as JSON"));
  });
  connect(mcp_, &QTextEdit::textChanged, this, [this] { updateMcpValidation(); });

  // Discover tab: lazily fetched signed catalog with a virtualized list.
  mcpDiscoverPane_ = new QWidget(page);
  mcpDiscoverPane_->setObjectName(QStringLiteral("mcpDiscoverPane"));
  auto *discoverLayout = new QVBoxLayout(mcpDiscoverPane_);
  discoverLayout->setContentsMargins(0, 0, 0, 0);
  discoverLayout->setSpacing(0);
  layout->addWidget(mcpDiscoverPane_);
  QVBoxLayout *discoverSection = addSection(
      discoverLayout, QStringLiteral("Discover"),
      QStringLiteral("Every entry comes from the signed LazyCode registry. LazyCode verifies "
                     "the signature and file hashes before showing a server; if the network is "
                     "unavailable it falls back to the bundled signed snapshot."));

  auto *discoverControls = new QWidget(mcpDiscoverPane_);
  auto *controlsLayout = new QHBoxLayout(discoverControls);
  controlsLayout->setContentsMargins(12, 10, 8, 10);
  controlsLayout->setSpacing(8);
  mcpDiscoverSearch_ = new QLineEdit(discoverControls);
  mcpDiscoverSearch_->setObjectName(QStringLiteral("mcpDiscoverSearch"));
  mcpDiscoverSearch_->setPlaceholderText(QStringLiteral("Search MCP servers…"));
  mcpDiscoverSearch_->setClearButtonEnabled(true);
  mcpDiscoverSearch_->setFixedHeight(32);
  applySearchFieldStyle(mcpDiscoverSearch_);
  mcpDiscoverCategory_ = new QComboBox(discoverControls);
  mcpDiscoverCategory_->setObjectName(QStringLiteral("mcpDiscoverCategory"));
  mcpDiscoverCategory_->addItem(QStringLiteral("All categories"), QStringLiteral("All"));
  mcpDiscoverCategory_->setMinimumWidth(160);
  controlsLayout->addWidget(mcpDiscoverSearch_, 1);
  controlsLayout->addWidget(mcpDiscoverCategory_, 0);
  discoverSection->addWidget(discoverControls);

  auto *discoverStatusRow = new QWidget(mcpDiscoverPane_);
  auto *discoverStatusLayout = new QHBoxLayout(discoverStatusRow);
  discoverStatusLayout->setContentsMargins(12, 2, 8, 8);
  discoverStatusLayout->setSpacing(8);
  mcpDiscoverStatus_ = mutedLabel(QStringLiteral("Loading servers…"));
  mcpDiscoverStatus_->setObjectName(QStringLiteral("mcpDiscoverStatus"));
  mcpDiscoverStatus_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  mcpDiscoverStatus_->setMinimumWidth(0);
  mcpDiscoverRetry_ = new QPushButton(QStringLiteral("Refresh"), discoverStatusRow);
  mcpDiscoverRetry_->setObjectName(QStringLiteral("mcpDiscoverRefresh"));
  mcpDiscoverRetry_->setFlat(true);
  mcpDiscoverRetry_->setCursor(Qt::PointingHandCursor);
  mcpDiscoverRetry_->setFont(uiFont(11));
  mcpDiscoverRetry_->setProperty("role", QStringLiteral("link"));
  discoverStatusLayout->addWidget(mcpDiscoverStatus_, 1);
  discoverStatusLayout->addWidget(mcpDiscoverRetry_, 0);
  discoverSection->addWidget(discoverStatusRow);

  mcpDiscoverModel_ = new McpDiscoverModel(this);
  mcpDiscoverList_ = new QListView(mcpDiscoverPane_);
  mcpDiscoverList_->setObjectName(QStringLiteral("mcpDiscoverList"));
  mcpDiscoverList_->setModel(mcpDiscoverModel_);
  mcpDiscoverList_->setItemDelegate(new McpDiscoverDelegate(mcpDiscoverModel_, mcpDiscoverList_));
  mcpDiscoverList_->setUniformItemSizes(true);
  mcpDiscoverList_->setSelectionMode(QAbstractItemView::NoSelection);
  mcpDiscoverList_->setMouseTracking(true);
  mcpDiscoverList_->viewport()->setMouseTracking(true);
  mcpDiscoverList_->setFrameShape(QFrame::NoFrame);
  mcpDiscoverList_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  mcpDiscoverList_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  mcpDiscoverList_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  mcpDiscoverList_->setMinimumHeight(430);
  mcpDiscoverList_->setPalette(paletteWithColor(Qt::transparent));
  mcpDiscoverList_->viewport()->setAutoFillBackground(false);
  mcpDiscoverList_->viewport()->setPalette(paletteWithColor(Qt::transparent));
  mcpDiscoverList_->viewport()->installEventFilter(this);
  discoverSection->addWidget(mcpDiscoverList_);

  mcpRegistry_ = new McpRegistryClient(this);
  mcpRegistry_->setCacheDir(paths::registryCacheDir());
  connect(mcpRegistry_, &McpRegistryClient::changed, this, [this] {
    refreshMcpDiscoverCategories();
    rebuildMcpDiscoverModel();
  });
  connect(mcpRegistry_, &McpRegistryClient::statusChanged, this,
          [this](const QString &status) {
            if (mcpDiscoverPane_ && mcpDiscoverPane_->isVisible()) setMcpDiscoverStatus(status);
          });
  connect(mcpRegistry_, &McpRegistryClient::failed, this, [this](const QString &message) {
    if (mcpDiscoverPane_ && mcpDiscoverPane_->isVisible())
      setMcpDiscoverStatus(QStringLiteral("Registry error: %1 — showing the bundled signed "
                                          "catalog.").arg(message));
  });
  connect(mcpRegistry_, static_cast<void (McpRegistryClient::*)(bool)>(&McpRegistryClient::loaded),
          this, [this](bool fromNetwork) {
            refreshMcpDiscoverCategories();
            rebuildMcpDiscoverModel();
            if (!fromNetwork) return;
            const bool filterActive = !mcpDiscoverQuery_.trimmed().isEmpty()
                || (mcpDiscoverCategoryValue_ != QStringLiteral("All")
                    && !mcpDiscoverCategoryValue_.isEmpty());
            if (filterActive && !mcpRegistry_->catalogLoaded()) {
              setMcpDiscoverStatus(QStringLiteral("Loading full catalog for filters…"));
              mcpRegistry_->fetchCatalog();
            }
          });
  connect(mcpRegistry_, &McpRegistryClient::pageFetched, this,
          [this](int page, bool ok, const QVector<McpRegistryEntry> &) {
            mcpDiscoverLoadingPage_ = false;
            if (!ok) setMcpDiscoverStatus(QStringLiteral("Could not load catalog page %1.").arg(page));
            rebuildMcpDiscoverModel();
          });
  connect(mcpRegistry_, &McpRegistryClient::catalogFetched, this,
          [this](bool ok, const QVector<McpRegistryEntry> &) {
            if (!ok) setMcpDiscoverStatus(QStringLiteral("Could not load the full catalog."));
            rebuildMcpDiscoverModel();
          });
  connect(mcpDiscoverSearch_, &QLineEdit::textChanged, this, [this](const QString &text) {
    mcpDiscoverQuery_ = text;
    const bool filterActive = !text.trimmed().isEmpty()
        || (mcpDiscoverCategoryValue_ != QStringLiteral("All")
            && !mcpDiscoverCategoryValue_.isEmpty());
    if (filterActive && !mcpRegistry_->catalogLoaded()) {
      setMcpDiscoverStatus(QStringLiteral("Loading full catalog for filters…"));
      mcpRegistry_->fetchCatalog();
    }
    rebuildMcpDiscoverModel();
  });
  connect(mcpDiscoverCategory_, &QComboBox::currentIndexChanged, this, [this](int) {
    mcpDiscoverCategoryValue_ = mcpDiscoverCategory_->currentData().toString();
    if (mcpDiscoverCategoryValue_.isEmpty()) mcpDiscoverCategoryValue_ = QStringLiteral("All");
    const bool filterActive = !mcpDiscoverQuery_.trimmed().isEmpty()
        || (mcpDiscoverCategoryValue_ != QStringLiteral("All")
            && !mcpDiscoverCategoryValue_.isEmpty());
    if (filterActive && !mcpRegistry_->catalogLoaded()) {
      setMcpDiscoverStatus(QStringLiteral("Loading full catalog for filters…"));
      mcpRegistry_->fetchCatalog();
    }
    rebuildMcpDiscoverModel();
  });
  connect(mcpDiscoverRetry_, &QPushButton::clicked, this, [this] {
    mcpDiscoverRefreshed_ = true;
    setMcpDiscoverStatus(QStringLiteral("Refreshing registry…"));
    mcpRegistry_->refresh();
  });
  connect(mcpDiscoverList_->verticalScrollBar(), &QScrollBar::valueChanged, this,
          [this](int value) {
            if (!mcpRegistry_ || !mcpRegistry_->loaded() || mcpDiscoverLoadingPage_
                || mcpRegistry_->catalogLoaded())
              return;
            const int page = mcpRegistry_->currentPage();
            if (page <= 0 || page >= mcpRegistry_->pages()) return;
            QScrollBar *bar = mcpDiscoverList_->verticalScrollBar();
            if (value < bar->maximum() - qMax(80, bar->pageStep())) return;
            mcpDiscoverLoadingPage_ = true;
            setMcpDiscoverStatus(QStringLiteral("Loading more servers…"));
            mcpRegistry_->fetchPage(page + 1);
          });
  mcpModeSwitcher_->onChanged = [this](int mode) { setMcpPageMode(mode); };

  QString bundledError;
  mcpRegistry_->loadBundled(&bundledError);
  refreshMcpDiscoverCategories();
  rebuildMcpDiscoverModel();
  mcpDiscoverPane_->hide();

  updateMcpValidation();
  layout->addStretch(1);
  return page;
}

bool SettingsDialog::parseMcpObject(QJsonObject *out, QString *error) const
{
  if (!mcp_) return false;
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(mcp_->toPlainText().toUtf8(), &parseError);
  if (parseError.error != QJsonParseError::NoError) {
    if (error)
      *error = QStringLiteral("Invalid JSON (offset %1): %2 — changes will not be saved until fixed.")
                   .arg(parseError.offset)
                   .arg(parseError.errorString());
    return false;
  }
  if (!doc.isObject()) {
    if (error)
      *error = QStringLiteral(
          "Expected a top-level JSON object — changes will not be saved until fixed.");
    return false;
  }
  if (out) *out = doc.object();
  if (error) error->clear();
  return true;
}

void SettingsDialog::updateMcpValidation()
{
  if (!mcp_ || !mcpError_ || !addServerButton_) return;
  QJsonObject root;
  QString error;
  if (!parseMcpObject(&root, &error)) {
    mcpError_->setText(error);
    mcpError_->show();
    addServerButton_->setEnabled(false);
    if (mcpListHost_) {
      for (QAbstractButton *button : mcpListHost_->findChildren<QAbstractButton *>())
        button->setEnabled(false);
    }
    return;
  }
  QString invalid;
  if (!validateMcpServerMap(root, &invalid)) {
    mcpError_->setText(invalid);
    mcpError_->show();
    addServerButton_->setEnabled(false);
    if (mcpListHost_) {
      for (QAbstractButton *button : mcpListHost_->findChildren<QAbstractButton *>())
        button->setEnabled(false);
    }
    rebuildMcpList();
    return;
  }
  mcpError_->hide();
  addServerButton_->setEnabled(true);
  rebuildMcpList();
}

void SettingsDialog::rebuildMcpList()
{
  if (!mcpListHost_ || !mcpListLayout_) return;
  while (QLayoutItem *item = mcpListLayout_->takeAt(0)) {
    if (QWidget *widget = item->widget()) {
      widget->hide();
      widget->deleteLater();
    }
    delete item;
  }
  mcpApiKeyEdits_.clear();
  mcpStatusLabels_.clear();
  mcpSignInButtons_.clear();
  QJsonObject root;
  QString error;
  if (!parseMcpObject(&root, &error)) return;
  if (root.isEmpty()) {
    auto *empty = mutedLabel(QStringLiteral("No servers yet"));
    empty->setContentsMargins(12, 10, 12, 10);
    mcpListLayout_->addWidget(empty);
    return;
  }
  const McpOAuthStore store(paths::secretsFile());
  for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
    const QString name = it.key();
    const QJsonObject entry = it.value().toObject();
    QString commandLine;
    const QString url = entry.value(QStringLiteral("url")).toString().trimmed();
    if (!url.isEmpty()) {
      QString mode = entry.value(QStringLiteral("transport")).toString().trimmed().toLower();
      if (mode.isEmpty())
        mode = entry.value(QStringLiteral("type")).toString().trimmed().toLower();
      commandLine = (mode == QStringLiteral("sse") || mode == QStringLiteral("http+sse"))
          ? QStringLiteral("SSE: ") + url
          : QStringLiteral("Streamable HTTP: ") + url;
    } else {
      QStringList command{entry.value(QStringLiteral("command")).toString()};
      for (const QJsonValue &arg : entry.value(QStringLiteral("args")).toArray())
        command << arg.toString();
      commandLine = command.join(QLatin1Char(' '));
    }

    auto *controls = new QWidget(mcpListHost_);
    controls->setFixedWidth(140);
    auto *controlsLayout = new QHBoxLayout(controls);
    controlsLayout->setContentsMargins(0, 0, 0, 0);
    controlsLayout->setSpacing(8);
    auto *remove = new QPushButton(QStringLiteral("Remove"), controls);
    remove->setFlat(true);
    remove->setCursor(Qt::PointingHandCursor);
    remove->setFont(uiFont(11));
    remove->setProperty("role", QStringLiteral("danger"));
    auto *toggle = new SwitchButton(controls);
    toggle->setProperty("mcpListSwitch", true);
    toggle->setAccessibleName(name);
    toggle->initChecked(!entry.value(QStringLiteral("disabled")).toBool());
    controlsLayout->addWidget(remove);
    controlsLayout->addWidget(toggle);

    auto *row = new SettingsRow(name, commandLine, controls, 3, mcpListHost_);
    row->setProperty("dynamicRow", true);
    row->setProperty("changed", draft_.mcpServers.value(name) != it.value()
                                    || mcpApiKeyTouched_.contains(name));
    mcpListLayout_->addWidget(row);

    connect(toggle, &QAbstractButton::toggled, this, [this, name](bool enabled) {
      QJsonObject current;
      QString problem;
      if (!parseMcpObject(&current, &problem)) return;
      QJsonObject updated = current.value(name).toObject();
      if (enabled)
        updated.remove(QStringLiteral("disabled"));
      else
        updated.insert(QStringLiteral("disabled"), true);
      current.insert(name, updated);
      const QByteArray json = QJsonDocument(current).toJson(QJsonDocument::Indented);
      if (mcp_ && mcp_->toPlainText().toUtf8() != json)
        mcp_->setPlainText(QString::fromUtf8(json));
    });
    connect(remove, &QPushButton::clicked, this, [this, name] {
      QJsonObject current;
      QString problem;
      if (!parseMcpObject(&current, &problem)) return;
      current.remove(name);
      mcpApiKeyTouched_.remove(name);
      mcpApiKeyDraft_.remove(name);
      mcp_->setPlainText(QString::fromUtf8(
          QJsonDocument(current).toJson(QJsonDocument::Indented)));
    });
    if (url.isEmpty()) continue;

    const QJsonObject auth = entry.value(QStringLiteral("auth")).toObject();
    QString authType = entry.value(QStringLiteral("authType")).toString().trimmed().toLower();
    if (authType.isEmpty())
      authType = auth.value(QStringLiteral("type")).toString().trimmed().toLower();
    QString apiKeyUrl = entry.value(QStringLiteral("apiKeyUrl")).toString().trimmed();
    if (apiKeyUrl.isEmpty()) apiKeyUrl = auth.value(QStringLiteral("apiKeyUrl")).toString().trimmed();
    QString registrationUrl = auth.value(QStringLiteral("registrationUrl")).toString().trimmed();
    if (registrationUrl.isEmpty())
      registrationUrl = entry.value(QStringLiteral("oauthRegistrationUrl")).toString().trimmed();
    if (registrationUrl.isEmpty())
      registrationUrl = entry.value(QStringLiteral("setupUrl")).toString().trimmed();
    const bool approvalRequired =
        entry.value(QStringLiteral("clientApprovalRequired")).toBool(false)
        || entry.value(QStringLiteral("needsSetup")).toBool(false)
        || auth.value(QStringLiteral("clientApprovalRequired")).toBool(false);
    const bool oauthRow = authType == QStringLiteral("oauth") || approvalRequired
        || !registrationUrl.isEmpty();
    const bool apiKeyRow = authType == QStringLiteral("api-key")
        || authType == QStringLiteral("bearer") || !apiKeyUrl.isEmpty();

    if (apiKeyRow) {
      auto *keyControls = new QWidget(mcpListHost_);
      auto *keyLayout = new QHBoxLayout(keyControls);
      keyLayout->setContentsMargins(0, 0, 0, 0);
      keyLayout->setSpacing(8);
      auto *keyEdit = new QLineEdit(keyControls);
      keyEdit->setObjectName(QStringLiteral("mcpApiKey_%1").arg(name));
      keyEdit->setEchoMode(QLineEdit::Password);
      keyEdit->setFixedWidth(170);
      keyEdit->setAccessibleName(QStringLiteral("API key for %1").arg(name));
      keyEdit->setPlaceholderText(store.apiKeyForServer(name).isEmpty()
                                      ? QStringLiteral("Paste API key")
                                      : QStringLiteral("Saved — type to replace"));
      if (mcpApiKeyTouched_.contains(name)) keyEdit->setText(mcpApiKeyDraft_.value(name));
      styleField(keyEdit);
      connect(keyEdit, &QLineEdit::textEdited, this, [this, name](const QString &text) {
        mcpApiKeyDraft_.insert(name, text);
        mcpApiKeyTouched_.insert(name);
      });
      keyLayout->addWidget(keyEdit);
      if (!apiKeyUrl.isEmpty()) {
        auto *link = new QPushButton(QStringLiteral("Get API key"), keyControls);
        link->setObjectName(QStringLiteral("mcpApiKeyLink_%1").arg(name));
        link->setFlat(true);
        link->setCursor(Qt::PointingHandCursor);
        link->setFont(uiFont(11));
        link->setProperty("role", QStringLiteral("link"));
        connect(link, &QPushButton::clicked, this,
                [apiKeyUrl] { QDesktopServices::openUrl(QUrl(apiKeyUrl)); });
        keyLayout->addWidget(link);
      }
      auto *keyRow = new SettingsRow(
          QStringLiteral("API key"),
          QStringLiteral("Stored in the secret store. Leave blank to keep the saved key."),
          keyControls, 3, mcpListHost_);
      keyRow->setProperty("dynamicRow", true);
      keyRow->setProperty("changed", mcpApiKeyTouched_.contains(name));
      mcpListLayout_->addWidget(keyRow);
      mcpApiKeyEdits_.insert(name, keyEdit);
    }

    if (oauthRow) {
      const McpOAuthTokens tokens = store.tokensForResource(url);
      const bool signedIn = tokens.valid() && !tokens.expired();
      const QString status = mcpAuthStates_.value(name);
      auto *authControls = new QWidget(mcpListHost_);
      auto *authLayout = new QHBoxLayout(authControls);
      authLayout->setContentsMargins(0, 0, 0, 0);
      authLayout->setSpacing(8);
      auto *statusLabel = new QLabel(
          mcpStatusText(status, approvalRequired, signedIn), authControls);
      statusLabel->setObjectName(QStringLiteral("mcpAuthStatus_%1").arg(name));
      statusLabel->setFont(uiFont(11));
      statusLabel->setProperty("role", QStringLiteral("muted"));
      const QString detail = mcpAuthDetails_.value(name);
      if (!detail.isEmpty()) statusLabel->setToolTip(detail);
      authLayout->addWidget(statusLabel);
      auto *signIn = new QPushButton(signedIn ? QStringLiteral("Reconnect")
                                              : QStringLiteral("Sign in"),
                                     authControls);
      signIn->setObjectName(QStringLiteral("mcpSignIn_%1").arg(name));
      signIn->setCursor(Qt::PointingHandCursor);
      connect(signIn, &QPushButton::clicked, this,
              [this, name] { emit mcpAuthRequested(name); });
      authLayout->addWidget(signIn);
      if (!registrationUrl.isEmpty()) {
        const QString vendor = auth.value(QStringLiteral("vendor")).toString().trimmed();
        auto *setup = new QPushButton(
            vendor.isEmpty() ? QStringLiteral("Register client")
                             : QStringLiteral("Register with %1").arg(vendor),
            authControls);
        setup->setObjectName(QStringLiteral("mcpAuthSetup_%1").arg(name));
        setup->setFlat(true);
        setup->setCursor(Qt::PointingHandCursor);
        setup->setFont(uiFont(11));
        setup->setProperty("role", QStringLiteral("link"));
        connect(setup, &QPushButton::clicked, this,
                [registrationUrl] { QDesktopServices::openUrl(QUrl(registrationUrl)); });
        authLayout->addWidget(setup);
      }
      QString hint = approvalRequired
          ? QStringLiteral("Needs setup: this provider requires an approved client registration.")
          : QStringLiteral("Uses OAuth with a browser sign-in and a local callback.");
      auto *authRow = new SettingsRow(QStringLiteral("Sign-in"), hint, authControls, 3,
                                      mcpListHost_);
      authRow->setProperty("dynamicRow", true);
      authRow->setProperty("changed", draft_.mcpServers.value(name) != it.value());
      mcpListLayout_->addWidget(authRow);
      mcpStatusLabels_.insert(name, statusLabel);
      mcpSignInButtons_.insert(name, signIn);
    }
  }
}

void SettingsDialog::setMcpAuthState(const QString &server, const QString &status,
                                     const QString &detail)
{
  mcpAuthStates_.insert(server, status);
  if (detail.isEmpty()) mcpAuthDetails_.remove(server);
  else mcpAuthDetails_.insert(server, detail);
  if (QLabel *label = mcpStatusLabels_.value(server)) {
    const QString text = mcpStatusText(status, false, false);
    label->setText(text);
    label->setToolTip(detail);
  }
  if (QPushButton *button = mcpSignInButtons_.value(server)) {
    if (status == QStringLiteral("ready") || status == QStringLiteral("connected"))
      button->setText(QStringLiteral("Reconnect"));
    else if (status == QStringLiteral("needs-auth") || status.isEmpty())
      button->setText(QStringLiteral("Sign in"));
  }
  updateMcpDiscoverStates();
}

void SettingsDialog::setMcpToolCount(const QString &server, int count)
{
  if (mcpToolCounts_.value(server, -1) == count) return;
  mcpToolCounts_.insert(server, qMax(0, count));
  updateMcpDiscoverStates();
}

void SettingsDialog::setMcpTestResult(const QString &server, bool ok, const QString &message)
{
  QPointer<QLabel> label = mcpTestLabels_.value(server);
  if (!label) return;
  label->setProperty("role", ok ? QStringLiteral("muted") : QStringLiteral("error"));
  if (label->style()) {
    label->style()->unpolish(label);
    label->style()->polish(label);
  }
  label->setText(message.isEmpty()
                     ? (ok ? QStringLiteral("Connected.") : QStringLiteral("Connection failed."))
                     : message);
}

void SettingsDialog::setMcpRegistryBaseUrl(const QString &url)
{
  if (mcpRegistry_) mcpRegistry_->setBaseUrl(url);
}

void SettingsDialog::setMcpDiscoverStatus(const QString &text)
{
  if (!mcpDiscoverStatus_) return;
  mcpDiscoverStatus_->setText(text);
  mcpDiscoverStatus_->setToolTip(text);
}

void SettingsDialog::setMcpPageMode(int mode)
{
  if (mcpInstalledPane_) mcpInstalledPane_->setVisible(mode == 0);
  if (mcpDiscoverPane_) mcpDiscoverPane_->setVisible(mode == 1);
  if (mode == 1 && !mcpDiscoverRefreshed_ && mcpRegistry_) {
    mcpDiscoverRefreshed_ = true;
    setMcpDiscoverStatus(QStringLiteral("Refreshing registry…"));
    mcpRegistry_->refresh();
  }
}

void SettingsDialog::refreshMcpDiscoverCategories()
{
  if (!mcpDiscoverCategory_ || !mcpRegistry_) return;
  QSet<QString> categories;
  for (const McpRegistryEntry &entry : mcpRegistry_->entries()) {
    if (!entry.category.trimmed().isEmpty()) categories.insert(entry.category);
  }
  QStringList sorted = categories.values();
  sorted.sort(Qt::CaseInsensitive);
  QSignalBlocker blocker(mcpDiscoverCategory_);
  mcpDiscoverCategory_->clear();
  mcpDiscoverCategory_->addItem(QStringLiteral("All categories"), QStringLiteral("All"));
  for (const QString &category : sorted)
    mcpDiscoverCategory_->addItem(category, category);
  int index = mcpDiscoverCategory_->findData(mcpDiscoverCategoryValue_);
  if (index < 0) {
    index = 0;
    mcpDiscoverCategoryValue_ = QStringLiteral("All");
  }
  mcpDiscoverCategory_->setCurrentIndex(index);
}

QString SettingsDialog::mcpEntryState(const McpRegistryEntry &entry, const QJsonObject &root,
                                      QString *detail) const
{
  if (detail) detail->clear();
  if (entry.availability == QStringLiteral("needs-setup")
      || entry.type == QStringLiteral("template")) {
    if (detail) *detail = QStringLiteral("Needs manual setup");
    return QStringLiteral("needs-setup");
  }
  if (!root.contains(entry.id)) return QStringLiteral("add");
  const QString status = mcpAuthStates_.value(entry.id);
  if (detail) *detail = mcpAuthDetails_.value(entry.id);
  if (status == QStringLiteral("failed") || status == QStringLiteral("error"))
    return QStringLiteral("failed");
  if (status == QStringLiteral("needs-auth")) return QStringLiteral("needs-sign-in");
  if (status == QStringLiteral("ready") || status == QStringLiteral("connected"))
    return QStringLiteral("connected");
  return QStringLiteral("connecting");
}

void SettingsDialog::updateMcpDiscoverStates()
{
  if (!mcpDiscoverModel_) return;
  QJsonObject root;
  QString parseError;
  if (mcp_ && parseMcpObject(&root, &parseError)) {
    // valid server map
  } else {
    root = QJsonObject{};
  }
  for (const McpRegistryEntry &entry : mcpDiscoverModel_->entries()) {
    QString detail;
    const QString state = mcpEntryState(entry, root, &detail);
    mcpDiscoverModel_->setState(entry.id, state, mcpToolCounts_.value(entry.id, 0), detail);
  }
}

void SettingsDialog::rebuildMcpDiscoverModel()
{
  if (!mcpRegistry_ || !mcpDiscoverModel_) return;
  const QString query = mcpDiscoverQuery_;
  const QString category = mcpDiscoverCategoryValue_.isEmpty()
      ? QStringLiteral("All")
      : mcpDiscoverCategoryValue_;
  const bool filterActive = !query.trimmed().isEmpty()
      || (category != QStringLiteral("All") && !category.isEmpty());
  QVector<McpRegistryEntry> list = filterActive
      ? mcpRegistry_->filter(query, category)
      : mcpRegistry_->entries();
  mcpDiscoverModel_->setEntries(list);
  updateMcpDiscoverStates();
  if (!mcpRegistry_->loaded()) {
    setMcpDiscoverStatus(QStringLiteral("Loading servers…"));
  } else if (mcpRegistry_->offlineCache()) {
    if (!mcpRegistry_->lastError().isEmpty()) {
      setMcpDiscoverStatus(QStringLiteral("Registry error: %1 — showing the bundled signed "
                                          "catalog (%2 servers).")
                               .arg(mcpRegistry_->lastError())
                               .arg(list.size()));
    } else {
      setMcpDiscoverStatus(QStringLiteral("Offline — using the bundled signed catalog (%1 servers).")
                               .arg(list.size()));
    }
  } else if (list.isEmpty()) {
    setMcpDiscoverStatus(filterActive ? QStringLiteral("No servers match your search.")
                                      : QStringLiteral("No servers available."));
  } else if (filterActive) {
    setMcpDiscoverStatus(QStringLiteral("%1 of %2 servers match.")
                             .arg(list.size())
                             .arg(qMax(mcpRegistry_->total(), list.size())));
  } else {
    const int loadedCount = list.size();
    const int total = qMax(mcpRegistry_->total(), loadedCount);
    if (loadedCount < total && !mcpRegistry_->catalogLoaded()) {
      setMcpDiscoverStatus(QStringLiteral("Showing %1 of %2 servers · scroll to load more")
                               .arg(loadedCount)
                               .arg(total));
    } else {
      setMcpDiscoverStatus(QStringLiteral("Showing all %1 servers").arg(loadedCount));
    }
  }
}

void SettingsDialog::quickAddRegistryEntry(const McpRegistryEntry &entry)
{
  const McpPrereqReport prereq = checkMcpPrerequisites(entry);
  bool hasRequiredField = false;
  for (const QJsonValue &value : entry.fields) {
    if (value.toObject().value(QStringLiteral("required")).toBool(false)) {
      hasRequiredField = true;
      break;
    }
  }
  if (!prereq.ok() || hasRequiredField || entry.availability == QStringLiteral("needs-setup")
      || entry.type == QStringLiteral("template")) {
    openRegistryDetails(entry);
    return;
  }
  tryAddRegistryEntry(entry, QJsonObject{}, nullptr, nullptr);
}

bool SettingsDialog::tryAddRegistryEntry(const McpRegistryEntry &entry,
                                         const QJsonObject &fieldValues,
                                         QLabel *problemLabel, std::function<void()> onDone)
{
  const auto fail = [this, problemLabel](const QString &message) {
    if (problemLabel) {
      problemLabel->setText(message);
      problemLabel->show();
    } else {
      emit toastRequested(message, true);
    }
    return false;
  };
  const McpPrereqReport prereq = checkMcpPrerequisites(entry);
  if (!prereq.ok()) {
    QStringList lines = prereq.guidance;
    if (lines.isEmpty()) lines << QStringLiteral("Prerequisites are not satisfied.");
    return fail(lines.join(QLatin1Char('\n')));
  }
  QString error;
  QString displayCommand;
  QJsonObject config = entry.buildServerConfig(fieldValues, &error, &displayCommand);
  if (config.isEmpty()) {
    return fail(error.isEmpty() ? QStringLiteral("Could not build this server's configuration.")
                                : error);
  }
  if (config.contains(QStringLiteral("command")) && !displayCommand.isEmpty()) {
    if (!confirmMcpCommandLaunch(this, entry.name, displayCommand)) return false;
  }

  // Store header secrets outside settings.json where the config model supports it.
  McpOAuthStore store(paths::secretsFile());
  QJsonObject headers = config.value(QStringLiteral("headers")).toObject();
  bool headersChanged = false;
  for (const QJsonValue &value : entry.fields) {
    const QJsonObject field = value.toObject();
    if (field.value(QStringLiteral("into")).toString() != QStringLiteral("header")
        || !field.value(QStringLiteral("secret")).toBool(false))
      continue;
    const QString key = field.value(QStringLiteral("key")).toString();
    const QString secretValue = fieldValues.value(key).toString().trimmed();
    if (key.isEmpty() || secretValue.isEmpty()) continue;
    store.setSecretHeaderForServer(entry.id, key, secretValue);
    if (headers.contains(key)) {
      headers.remove(key);
      headersChanged = true;
    }
  }
  if (headersChanged) {
    if (headers.isEmpty()) config.remove(QStringLiteral("headers"));
    else config.insert(QStringLiteral("headers"), headers);
  }

  QJsonObject current;
  QString parseError;
  if (!parseMcpObject(&current, &parseError)) return fail(parseError);
  current.insert(entry.id, config);
  mcp_->setPlainText(QString::fromUtf8(QJsonDocument(current).toJson(QJsonDocument::Indented)));
  mcpAuthStates_.insert(entry.id, QStringLiteral("connecting"));
  mcpAuthDetails_.remove(entry.id);
  mcpToolCounts_.insert(entry.id, 0);
  updateMcpDiscoverStates();
  emit toastRequested(QStringLiteral("Added %1").arg(entry.name), false);
  emit mcpServerAddRequested(entry.id, config);
  if (onDone) onDone();
  return true;
}

void SettingsDialog::runRegistryConnectionTest(const McpRegistryEntry &entry,
                                               const QJsonObject &fieldValues,
                                               QLabel *resultLabel)
{
  if (!resultLabel) return;
  auto setResult = [resultLabel](const QString &text, bool ok) {
    resultLabel->setProperty("role", ok ? QStringLiteral("muted") : QStringLiteral("error"));
    if (resultLabel->style()) {
      resultLabel->style()->unpolish(resultLabel);
      resultLabel->style()->polish(resultLabel);
    }
    resultLabel->setText(text);
    resultLabel->show();
  };
  const McpPrereqReport prereq = checkMcpPrerequisites(entry);
  if (!prereq.ok()) {
    setResult(prereq.guidance.isEmpty() ? QStringLiteral("Prerequisites are not satisfied.")
                                       : prereq.guidance.join(QLatin1Char('\n')),
              false);
    return;
  }
  QString error;
  QString display;
  const QJsonObject config = entry.buildServerConfig(fieldValues, &error, &display);
  if (config.isEmpty()) {
    setResult(error.isEmpty() ? QStringLiteral("Could not build this server's configuration.")
                             : error,
              false);
    return;
  }
  mcpTestLabels_.insert(entry.id, resultLabel);
  setResult(QStringLiteral("Testing connection…"), true);
  emit mcpConnectionTestRequested(entry.id, config);
}

void SettingsDialog::openRegistryDetails(const McpRegistryEntry &entry)
{
  auto *dialog = new GlassDialog(this);
  dialog->setControlled(true);
  dialog->setObjectName(QStringLiteral("mcpRegistryDetails"));
  dialog->setTitle(entry.name);
  dialog->setDescription(entry.vendor.isEmpty()
                             ? entry.description
                             : QStringLiteral("%1 · %2").arg(entry.vendor, entry.description));

  auto *content = new QWidget(dialog);
  auto *layout = new QVBoxLayout(content);
  layout->setContentsMargins(0, 6, 0, 0);
  layout->setSpacing(8);

  if (!entry.category.isEmpty()) {
    auto *meta = mutedLabel(QStringLiteral("%1 · %2 · %3")
                                .arg(entry.category, entry.type, entry.auth));
    meta->setParent(content);
    layout->addWidget(meta);
  }

  struct FieldEdit {
    QJsonObject field;
    QLineEdit *edit = nullptr;
  };
  QVector<FieldEdit> fieldEdits;
  for (const QJsonValue &value : entry.fields) {
    const QJsonObject field = value.toObject();
    const QString key = field.value(QStringLiteral("key")).toString();
    if (key.isEmpty()) continue;
    const QString label = field.value(QStringLiteral("label")).toString(key);
    auto *fieldLabel = new QLabel(label, content);
    fieldLabel->setFont(uiFont(11));
    fieldLabel->setProperty("role", QStringLiteral("body"));
    layout->addWidget(fieldLabel);
    auto *edit = new QLineEdit(content);
    edit->setObjectName(QStringLiteral("mcpRegistryField_%1").arg(key));
    edit->setPlaceholderText(field.value(QStringLiteral("placeholder")).toString());
    if (field.value(QStringLiteral("secret")).toBool(false))
      edit->setEchoMode(QLineEdit::Password);
    styleField(edit);
    layout->addWidget(edit);
    fieldEdits.append(FieldEdit{field, edit});
    if (field.value(QStringLiteral("secret")).toBool(false) && !entry.apiKeyUrl.isEmpty()) {
      auto *link = new QPushButton(QStringLiteral("Get API key"), content);
      link->setFlat(true);
      link->setCursor(Qt::PointingHandCursor);
      link->setFont(uiFont(11));
      link->setProperty("role", QStringLiteral("link"));
      connect(link, &QPushButton::clicked, this,
              [url = entry.apiKeyUrl] { QDesktopServices::openUrl(QUrl(url)); });
      layout->addWidget(link, 0, Qt::AlignLeft);
    }
  }

  if (!entry.setup.isEmpty()) {
    auto *setupTitle = new QLabel(QStringLiteral("Setup checklist"), content);
    setupTitle->setFont(uiFont(11, QFont::DemiBold));
    setupTitle->setProperty("role", QStringLiteral("body"));
    layout->addWidget(setupTitle);
    for (const QString &step : entry.setup) {
      auto *item = mutedLabel(QStringLiteral("• ") + step);
      item->setParent(content);
      layout->addWidget(item);
    }
  }

  const McpPrereqReport prereq = checkMcpPrerequisites(entry);
  QStringList prereqLines;
  if (!entry.editor.isEmpty()) {
    const bool running = isMcpEditorRunning(entry.editor);
    prereqLines << QStringLiteral("Editor check: %1 is %2.")
                       .arg(entry.name, running ? QStringLiteral("open")
                                                : QStringLiteral("not detected"));
  }
  prereqLines << prereq.guidance;
  prereqLines.removeAll(QString());
  if (!prereqLines.isEmpty()) {
    auto *prereqLabel = prereq.ok() ? mutedLabel(prereqLines.join(QLatin1Char('\n')))
                                    : errorLabel(prereqLines.join(QLatin1Char('\n')));
    prereqLabel->setParent(content);
    layout->addWidget(prereqLabel);
  }

  if (!entry.safety.isEmpty()) {
    auto *safety = mutedLabel(QStringLiteral("Safety: ") + entry.safety);
    safety->setParent(content);
    layout->addWidget(safety);
  }
  if (!entry.testConnection.isEmpty()) {
    auto *testHint = mutedLabel(QStringLiteral("Test connection: ") + entry.testConnection);
    testHint->setParent(content);
    layout->addWidget(testHint);
  }

  auto *resultLabel = mutedLabel(QString());
  resultLabel->setParent(content);
  resultLabel->setObjectName(QStringLiteral("mcpRegistryTestResult_%1").arg(entry.id));
  resultLabel->hide();
  layout->addWidget(resultLabel);

  auto addLink = [this, content, layout](const QString &label, const QString &url) {
    if (url.trimmed().isEmpty()) return;
    auto *button = new QPushButton(label, content);
    button->setFlat(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setFont(uiFont(11));
    button->setProperty("role", QStringLiteral("link"));
    connect(button, &QPushButton::clicked, this,
            [url] { QDesktopServices::openUrl(QUrl(url)); });
    layout->addWidget(button, 0, Qt::AlignLeft);
  };
  addLink(QStringLiteral("Documentation"), entry.sourceDocs);
  for (const QJsonValue &value : entry.links) {
    const QJsonObject link = value.toObject();
    addLink(link.value(QStringLiteral("label")).toString(QStringLiteral("Link")),
            link.value(QStringLiteral("url")).toString());
  }
  if (!entry.alternatives.isEmpty()) {
    auto *altTitle = new QLabel(QStringLiteral("Alternatives"), content);
    altTitle->setFont(uiFont(11, QFont::DemiBold));
    altTitle->setProperty("role", QStringLiteral("body"));
    layout->addWidget(altTitle);
    for (const QJsonValue &value : entry.alternatives) {
      const QJsonObject alt = value.toObject();
      const QString name = alt.value(QStringLiteral("name")).toString();
      const QString notes = alt.value(QStringLiteral("notes")).toString();
      auto *altLabel = mutedLabel(notes.isEmpty() ? name : QStringLiteral("%1 — %2").arg(name, notes));
      altLabel->setParent(content);
      layout->addWidget(altLabel);
      addLink(QStringLiteral("Open %1").arg(name), alt.value(QStringLiteral("url")).toString());
    }
  }

  auto *problemLabel = errorLabel();
  problemLabel->setParent(content);
  problemLabel->setObjectName(QStringLiteral("mcpRegistryProblem"));
  problemLabel->hide();
  layout->addWidget(problemLabel);

  const bool needsSetup = entry.availability == QStringLiteral("needs-setup")
      || entry.type == QStringLiteral("template");
  if (needsSetup) {
    auto *note = mutedLabel(QStringLiteral("Needs setup: this provider requires its own "
                                           "endpoint or client registration. LazyCode will not "
                                           "reuse another app's OAuth client."));
    note->setParent(content);
    layout->addWidget(note);
  } else if (!entry.supportsCurrentPlatform()) {
    auto *note = errorLabel(QStringLiteral("This connector is not supported on this operating "
                                           "system."));
    note->setParent(content);
    layout->addWidget(note);
  }

  dialog->setContentWidget(content);

  auto *cancel = new GlassButton(needsSetup ? QStringLiteral("Close") : QStringLiteral("Cancel"),
                                 dialog);
  cancel->setObjectName(QStringLiteral("mcpRegistryCancel"));
  QList<GlassButton *> actions{cancel};
  GlassButton *testButton = nullptr;
  GlassButton *addButton = nullptr;
  if (!needsSetup) {
    testButton = new GlassButton(QStringLiteral("Test connection"), dialog);
    testButton->setObjectName(QStringLiteral("mcpRegistryTest"));
    testButton->setEnabled(entry.supportsCurrentPlatform());
    actions.append(testButton);
    addButton = new GlassButton(entry.fields.isEmpty() ? QStringLiteral("Add")
                                                       : QStringLiteral("Add server"),
                                dialog);
    addButton->setObjectName(QStringLiteral("mcpRegistryAdd"));
    addButton->setProperty("role", QStringLiteral("primary"));
    addButton->setEnabled(entry.supportsCurrentPlatform());
    actions.append(addButton);
  }
  dialog->setActions(actions);

  const auto fieldValues = [fieldEdits] {
    QJsonObject values;
    for (const FieldEdit &field : fieldEdits) {
      const QString key = field.field.value(QStringLiteral("key")).toString();
      if (!key.isEmpty() && field.edit) values.insert(key, field.edit->text().trimmed());
    }
    return values;
  };

  connect(cancel, &QAbstractButton::clicked, dialog, [dialog] { dialog->setOpen(false); });
  if (testButton) {
    connect(testButton, &QAbstractButton::clicked, this, [this, entry, dialog, resultLabel,
                                                           fieldValues] {
      QPointer<GlassDialog> guard(dialog);
      if (!guard) return;
      mcpTestLabels_.insert(entry.id, resultLabel);
      runRegistryConnectionTest(entry, fieldValues(), resultLabel);
    });
  }
  if (addButton) {
    connect(addButton, &QAbstractButton::clicked, this,
            [this, entry, dialog, problemLabel, fieldValues] {
              QPointer<GlassDialog> guard(dialog);
              tryAddRegistryEntry(entry, fieldValues(), problemLabel, [guard] {
                if (guard) guard->setOpen(false);
              });
            });
  }
  connect(dialog, &QObject::destroyed, this, [this, id = entry.id] {
    mcpTestLabels_.remove(id);
  });
  connect(dialog, &GlassDialog::openChangeRequested, dialog,
          [dialog](bool open) { dialog->setOpen(open); });
  connect(dialog, &GlassDialog::openChanged, dialog, [dialog](bool open) {
    if (!open) QTimer::singleShot(170, dialog, &QObject::deleteLater);
  });
  dialog->setOpen(true);
}

void SettingsDialog::openAddServer()
{
  if (!mcp_) return;
  QJsonObject existing;
  QString parseProblem;
  if (!parseMcpObject(&existing, &parseProblem)) {
    updateMcpValidation();
    return;
  }

  auto *dialog = new GlassDialog(this);
  dialog->setControlled(true);
  dialog->setTitle(QStringLiteral("Add server"));
  dialog->setDescription(QStringLiteral("Configure an MCP server the agent can call."));

  auto *content = new QWidget(dialog);
  auto *contentLayout = new QVBoxLayout(content);
  contentLayout->setContentsMargins(0, 6, 0, 0);
  contentLayout->setSpacing(8);

  auto *mode = new McpModeSegmentedControl({QStringLiteral("Form"), QStringLiteral("JSON")}, content);
  mode->setProperty("addServerMode", true);
  contentLayout->addWidget(mode, 0, Qt::AlignLeft);

  auto *stack = new QStackedWidget(content);
  contentLayout->addWidget(stack, 1);

  auto *form = new QWidget(stack);
  auto *formLayout = new QVBoxLayout(form);
  formLayout->setContentsMargins(0, 4, 0, 0);
  formLayout->setSpacing(6);
  auto *nameEdit = new QLineEdit(form);
  nameEdit->setObjectName(QStringLiteral("addServerName"));
  nameEdit->setPlaceholderText(QStringLiteral("filesystem"));
  styleField(nameEdit);
  auto *commandEdit = new QLineEdit(form);
  commandEdit->setObjectName(QStringLiteral("addServerCommand"));
  commandEdit->setPlaceholderText(QStringLiteral("npx"));
  styleField(commandEdit);
  auto *argsEdit = new QPlainTextEdit(form);
  argsEdit->setObjectName(QStringLiteral("addServerArgs"));
  argsEdit->setPlaceholderText(
      QStringLiteral("-y\n@modelcontextprotocol/server-filesystem\n/path/to/project"));
  argsEdit->setFixedHeight(92);
  argsEdit->setTabChangesFocus(true);
  styleField(argsEdit);
  auto *urlEdit = new QLineEdit(form);
  urlEdit->setObjectName(QStringLiteral("addServerUrl"));
  urlEdit->setPlaceholderText(QStringLiteral("https://example.com/mcp (alternative to command)"));
  styleField(urlEdit);
  auto *headersEdit = new QPlainTextEdit(form);
  headersEdit->setObjectName(QStringLiteral("addServerHeaders"));
  headersEdit->setPlaceholderText(QStringLiteral("Authorization: Bearer token"));
  headersEdit->setFixedHeight(56);
  headersEdit->setTabChangesFocus(true);
  styleField(headersEdit);
  auto *envEdit = new QPlainTextEdit(form);
  envEdit->setObjectName(QStringLiteral("addServerEnv"));
  envEdit->setPlaceholderText(QStringLiteral("API_KEY=your-key"));
  envEdit->setFixedHeight(56);
  envEdit->setTabChangesFocus(true);
  styleField(envEdit);
  const auto addField = [form, formLayout](const QString &title, const QString &fieldHint,
                                           QWidget *field) {
    auto *label = new QLabel(title, form);
    label->setFont(uiFont(11));
    label->setProperty("role", QStringLiteral("body"));
    formLayout->addWidget(label);
    if (!fieldHint.isEmpty()) {
      auto *muted = mutedLabel(fieldHint);
      muted->setParent(form);
      formLayout->addWidget(muted);
    }
    field->setParent(form);
    field->setAccessibleName(title);
    formLayout->addWidget(field);
  };
  addField(QStringLiteral("Name"), QString(), nameEdit);
  addField(QStringLiteral("Command"), QStringLiteral("For a local stdio server. Leave empty to use a URL."),
           commandEdit);
  addField(QStringLiteral("Arguments"), QStringLiteral("One per line"), argsEdit);
  addField(QStringLiteral("URL"), QStringLiteral("Streamable HTTP MCP endpoint (e.g. https://host/mcp)"),
           urlEdit);
  addField(QStringLiteral("Headers"), QStringLiteral("Optional. Header: value, one per line. Saved as plain text."),
           headersEdit);
  addField(QStringLiteral("Environment variables"),
           QStringLiteral("Optional. KEY=value, one per line. Saved as plain text."), envEdit);
  stack->addWidget(form);

  auto *jsonPage = new QWidget(stack);
  auto *jsonLayout = new QVBoxLayout(jsonPage);
  jsonLayout->setContentsMargins(0, 4, 0, 0);
  auto *jsonEdit = new QPlainTextEdit(jsonPage);
  jsonEdit->setObjectName(QStringLiteral("addServerJson"));
  jsonEdit->setPlaceholderText(
      QStringLiteral("{\"name\": {\"command\": \"npx\", \"args\": [], \"env\": {}}}"));
  jsonEdit->setAccessibleName(QStringLiteral("Server JSON"));
  styleField(jsonEdit);
  jsonLayout->addWidget(jsonEdit);
  stack->addWidget(jsonPage);
  stack->setCurrentIndex(0);

  auto *problemLabel = errorLabel();
  problemLabel->setObjectName(QStringLiteral("addServerError"));
  problemLabel->hide();
  contentLayout->addWidget(problemLabel);
  contentLayout->addWidget(mutedLabel(QStringLiteral("The server connects when you save.")));

  dialog->setContentWidget(content);
  auto *cancelButton = new GlassButton(QStringLiteral("Cancel"), dialog);
  cancelButton->setObjectName(QStringLiteral("addServerCancel"));
  auto *addButton = new GlassButton(QStringLiteral("Add server"), dialog);
  addButton->setObjectName(QStringLiteral("addServerConfirm"));
  dialog->setActions({cancelButton, addButton});

  const auto lines = [](const QPlainTextEdit *edit) {
    QStringList out;
    for (const QString &line : edit->toPlainText().split(QLatin1Char('\n')))
      if (!line.trimmed().isEmpty()) out << line.trimmed();
    return out;
  };
  const auto buildFromForm = [=](QJsonObject *out, QString *error) {
    const QString name = nameEdit->text().trimmed();
    const QString command = commandEdit->text().trimmed();
    const QString url = urlEdit->text().trimmed();
    if (command.isEmpty() && url.isEmpty()) {
      if (error) *error = QStringLiteral("Enter a command.");
      return false;
    }
    QJsonObject entry;
    if (!url.isEmpty() && command.isEmpty()) {
      QJsonObject headers;
      for (const QString &line : lines(headersEdit)) {
        const int at = line.indexOf(QLatin1Char(':'));
        if (at < 1) {
          if (error) *error = QStringLiteral("Write \"%1\" as Header: value.").arg(line);
          return false;
        }
        headers.insert(line.left(at).trimmed(), line.mid(at + 1).trimmed());
      }
      entry.insert(QStringLiteral("url"), url);
      if (!headers.isEmpty()) entry.insert(QStringLiteral("headers"), headers);
    } else {
      QJsonObject env;
      for (const QString &line : lines(envEdit)) {
        const int at = line.indexOf(QLatin1Char('='));
        if (at < 1) {
          if (error) *error = QStringLiteral("Write \"%1\" as KEY=value.").arg(line);
          return false;
        }
        env.insert(line.left(at), line.mid(at + 1));
      }
      entry.insert(QStringLiteral("command"), command);
      entry.insert(QStringLiteral("args"), QJsonArray::fromStringList(lines(argsEdit)));
      if (!env.isEmpty()) entry.insert(QStringLiteral("env"), env);
    }
    if (out) *out = QJsonObject{{name, entry}};
    return true;
  };
  const auto prefillJson = [=] {
    if (mode->current() != 1 || nameEdit->text().trimmed().isEmpty()) return;
    QJsonObject draft;
    QString error;
    if (buildFromForm(&draft, &error))
      jsonEdit->setPlainText(QString::fromUtf8(QJsonDocument(draft).toJson()));
  };
  mode->onChanged = [=](int index) {
    stack->setCurrentIndex(index);
    problemLabel->clear();
    problemLabel->hide();
    if (index == 1) prefillJson();
  };
  QObject::connect(nameEdit, &QLineEdit::textChanged, dialog, [prefillJson] { prefillJson(); });

  const auto showProblem = [=](const QString &problem) {
    problemLabel->setText(problem);
    problemLabel->setVisible(!problem.isEmpty());
  };
  const auto validate = [=](const QJsonObject &data, QString *problem) {
    if (data.isEmpty()) {
      if (problem) *problem = QStringLiteral("Add at least one server.");
      return false;
    }
    for (auto it = data.constBegin(); it != data.constEnd(); ++it) {
      const QString key = it.key();
      if (key.trimmed().isEmpty()) {
        if (problem) *problem = QStringLiteral("Enter a name.");
        return false;
      }
      if (existing.contains(key)) {
        if (problem)
          *problem = QStringLiteral("A server named \"%1\" already exists.").arg(key);
        return false;
      }
      if (!validateMcpServerEntry(key, it.value(), problem)) return false;
    }
    if (problem) problem->clear();
    return true;
  };

  QObject::connect(cancelButton, &QAbstractButton::clicked, dialog,
                   [dialog] { dialog->setOpen(false); });
  QObject::connect(addButton, &QAbstractButton::clicked, dialog, [=, this] {
    QJsonObject data;
    QString problem;
    if (mode->current() == 1) {
      QJsonParseError parseError;
      const QJsonDocument doc =
          QJsonDocument::fromJson(jsonEdit->toPlainText().toUtf8(), &parseError);
      if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        problem = QStringLiteral("This is not a valid JSON object.");
      } else {
        data = doc.object();
      }
    } else {
      const QString name = nameEdit->text().trimmed();
      if (name.isEmpty())
        problem = QStringLiteral("Enter a name.");
      else if (existing.contains(name))
        problem = QStringLiteral("A server named \"%1\" already exists.").arg(name);
      else
        buildFromForm(&data, &problem);
    }
    if (problem.isEmpty()) validate(data, &problem);
    showProblem(problem);
    if (!problem.isEmpty()) return;

    QJsonObject merged = existing;
    for (auto it = data.constBegin(); it != data.constEnd(); ++it)
      merged.insert(it.key(), it.value());
    mcp_->setPlainText(QString::fromUtf8(
        QJsonDocument(merged).toJson(QJsonDocument::Indented)));
    dialog->setOpen(false);
  });
  QObject::connect(dialog, &GlassDialog::openChangeRequested, dialog,
                   [dialog](bool open) {
                     if (!open) dialog->setOpen(false);
                   });
  QObject::connect(dialog, &GlassDialog::openChanged, dialog, [dialog](bool open) {
    if (!open) QTimer::singleShot(170, dialog, &QObject::deleteLater);
  });

  dialog->setOpen(true);
  nameEdit->setFocus();
  QTimer::singleShot(280, dialog, [nameEdit] {
    if (nameEdit) nameEdit->setFocus();
  });
}

QWidget *SettingsDialog::buildPermissionsPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("Permissions")));
  layout->addSpacing(4);
  layout->addWidget(subtitleLabel(QStringLiteral("What the agent may do without asking you.")));

  QVBoxLayout *mode = addSection(
      layout, QStringLiteral("Permission mode"),
      QStringLiteral("The default access level for new tasks. These gates are enforced in the "
                     "main process, not only in the UI."));
  auto *presetBox = new QWidget(page);
  auto *presetLayout = new QVBoxLayout(presetBox);
  presetLayout->setContentsMargins(12, 4, 8, 8);
  presetLayout->setSpacing(6);

  const PermissionPreset initial =
      presetForAccess(draft_.permissionRead, draft_.permissionWrite, draft_.permissionCommands);
  for (PermissionPreset preset : selectablePresets()) {
    auto *presetCard = new PermissionPresetCard(preset, presetBox);
    presetCard->setProperty("ignoreDirty", true);
    presetCard->setObjectName(QStringLiteral("permissionPreset_") + presetId(preset));
    presetCard->setAccessibleName(presetLabel(preset));
    presetCard->setAccessibleDescription(presetDescription(preset));
    presetCard->setToolTip(presetDescription(preset));
    presetCard->setChecked(preset == initial);
    connect(presetCard, &QAbstractButton::clicked, this, [this, preset] {
      const PermissionPreset now = presetForAccess(
          permissionRead_ && permissionRead_->isChecked(),
          permissionWrite_ && permissionWrite_->isChecked(),
          permissionCommands_ && permissionCommands_->isChecked());
      if (preset == now) {
        syncPermissionPreset();
        return;
      }
      if (presetNeedsConfirmation(preset)) {
        pendingPermissionPreset_ = preset;
        if (permissionRiskAck_) permissionRiskAck_->setChecked(false);
        if (permissionRiskEnable_) permissionRiskEnable_->setEnabled(false);
        if (permissionRiskCard_) permissionRiskCard_->show();
        syncPermissionPreset();
        return;
      }
      applyPermissionPreset(preset);
    });
    permissionPresetCards_.append(presetCard);
    presetLayout->addWidget(presetCard);
  }

  permissionPresetSummary_ = new QLabel(presetBox);
  permissionPresetSummary_->setFont(uiFont(10));
  permissionPresetSummary_->setWordWrap(true);
  permissionPresetSummary_->setProperty("role", QStringLiteral("muted"));
  presetLayout->addWidget(permissionPresetSummary_);

  permissionRiskCard_ = new QWidget(presetBox);
  permissionRiskCard_->setObjectName(QStringLiteral("permissionRiskCard"));
  permissionRiskCard_->setAttribute(Qt::WA_StyledBackground, true);
  auto *riskLayout = new QVBoxLayout(permissionRiskCard_);
  riskLayout->setContentsMargins(14, 12, 14, 12);
  riskLayout->setSpacing(8);
  auto *riskTitle = roleLabel(QStringLiteral("Enable Full access?"), "error");
  riskTitle->setParent(permissionRiskCard_);
  riskTitle->setFont(uiFont(12, QFont::DemiBold));
  riskLayout->addWidget(riskTitle);
  auto *riskDesc = mutedLabel(
      QStringLiteral("Full access reduces confirmation steps and lets the agent perform more "
                     "actions directly, including file changes and external commands. Only use "
                     "it when you trust the tasks ahead."));
  riskDesc->setParent(permissionRiskCard_);
  riskLayout->addWidget(riskDesc);
  permissionRiskAck_ =
      new QCheckBox(QStringLiteral("I understand the risks and want to continue"),
                    permissionRiskCard_);
  permissionRiskAck_->setObjectName(QStringLiteral("permissionRiskAck"));
  permissionRiskAck_->setProperty("ignoreDirty", true);
  permissionRiskAck_->setFont(uiFont(12));
  riskLayout->addWidget(permissionRiskAck_);
  auto *riskButtons = new QHBoxLayout;
  riskButtons->addStretch(1);
  auto *riskCancel = new QPushButton(QStringLiteral("Cancel"), permissionRiskCard_);
  auto *riskEnable = new QPushButton(QStringLiteral("Enable Full access"), permissionRiskCard_);
  riskEnable->setObjectName(QStringLiteral("permissionRiskEnable"));
  riskEnable->setProperty("role", QStringLiteral("primary"));
  permissionRiskEnable_ = riskEnable;
  riskEnable->setEnabled(false);
  connect(permissionRiskAck_, &QCheckBox::toggled, riskEnable, &QWidget::setEnabled);
  connect(riskCancel, &QPushButton::clicked, this, [this] {
    pendingPermissionPreset_ = PermissionPreset::Custom;
    if (permissionRiskAck_) permissionRiskAck_->setChecked(false);
    if (permissionRiskEnable_) permissionRiskEnable_->setEnabled(false);
    if (permissionRiskCard_) permissionRiskCard_->hide();
    syncPermissionPreset();
  });
  connect(riskEnable, &QPushButton::clicked, this, [this] {
    const PermissionPreset preset = pendingPermissionPreset_;
    pendingPermissionPreset_ = PermissionPreset::Custom;
    if (permissionRiskAck_) permissionRiskAck_->setChecked(false);
    if (permissionRiskCard_) permissionRiskCard_->hide();
    applyPermissionPreset(preset);
  });
  riskButtons->addWidget(riskCancel);
  riskButtons->addWidget(riskEnable);
  riskLayout->addLayout(riskButtons);
  permissionRiskCard_->hide();
  presetLayout->addWidget(permissionRiskCard_);
  mode->addWidget(presetBox);

  QVBoxLayout *access = addSection(
      layout, QStringLiteral("Fine-grained access"),
      QStringLiteral("The individual tool gates behind the mode. Changing one selects Custom "
                     "when the combination no longer matches a preset."));
  struct PermRow {
    QString title;
    QString desc;
    bool value;
    SwitchButton **target;
  };
  const QVector<PermRow> rows{
      {QStringLiteral("Read project files"),
       QStringLiteral("List, read and search files in the open project so the model can build context. Without this, LazyCode cannot inspect your code."),
       draft_.permissionRead, &permissionRead_},
      {QStringLiteral("Edit project files"),
       QStringLiteral("Create and modify files. Every edit is shown as a diff and can be reverted from the task."),
       draft_.permissionWrite, &permissionWrite_},
      {QStringLiteral("Run commands"),
       QStringLiteral("Execute shell commands inside the project, capped at 20 seconds per command. Review prompts before enabling this."),
       draft_.permissionCommands, &permissionCommands_},
  };
  for (const PermRow &row : rows) {
    auto *toggle = new SwitchButton(page);
    toggle->initChecked(row.value);
    *row.target = toggle;
    connect(toggle, &QAbstractButton::toggled, this, [this](bool) {
      pendingPermissionPreset_ = PermissionPreset::Custom;
      if (permissionRiskCard_) permissionRiskCard_->hide();
      syncPermissionPreset();
    });
    addSettingRow(access, 5, row.title, row.desc, toggle);
  }
  sandbox_ = new SwitchButton(page);
  sandbox_->initChecked(draft_.sandbox);
  addSettingRow(access, 5, QStringLiteral("Sandbox commands"),
                QStringLiteral("Use the SDK sandbox for shell commands when the platform supports it."),
                sandbox_);

  auto *notice = new QWidget(page);
  notice->setObjectName(QStringLiteral("settingsNotice"));
  notice->setAttribute(Qt::WA_StyledBackground, true);
  auto *noticeLayout = new QHBoxLayout(notice);
  noticeLayout->setContentsMargins(12, 10, 12, 10);
  noticeLayout->setSpacing(8);
  auto *noticeIcon = new QLabel(notice);
  noticeIcon->setPixmap(iconPixmap(QStringLiteral("shield"), 14, theme().violet, devicePixelRatioF()));
  noticeLayout->addWidget(noticeIcon, 0, Qt::AlignTop);
  auto *noticeText = new QLabel(
      QStringLiteral("<strong>Local by design.</strong> Files never leave this machine except as "
                     "context in requests to the endpoint you choose. The renderer has no direct "
                     "filesystem access."),
      notice);
  noticeText->setTextFormat(Qt::RichText);
  noticeText->setFont(uiFont(12));
  noticeText->setWordWrap(true);
  noticeText->setProperty("role", QStringLiteral("muted"));
  noticeLayout->addWidget(noticeText, 1);
  layout->addSpacing(12);
  layout->addWidget(notice);

  syncPermissionPreset();
  layout->addStretch(1);
  return page;
}

void SettingsDialog::applyPermissionPreset(PermissionPreset preset)
{
  if (preset == PermissionPreset::Custom) return;
  const PermissionAccess access = accessForPreset(preset);
  if (permissionRead_) permissionRead_->setChecked(access.read);
  if (permissionWrite_) permissionWrite_->setChecked(access.write);
  if (permissionCommands_) permissionCommands_->setChecked(access.commands);
  if (permissionRiskCard_) permissionRiskCard_->hide();
  syncPermissionPreset();
}

void SettingsDialog::syncPermissionPreset()
{
  if (!permissionRead_ || !permissionWrite_ || !permissionCommands_) return;
  const PermissionPreset preset =
      presetForAccess(permissionRead_->isChecked(), permissionWrite_->isChecked(),
                      permissionCommands_->isChecked());
  for (QAbstractButton *card : permissionPresetCards_) {
    auto *presetCard = static_cast<PermissionPresetCard *>(card);
    const bool checked = presetCard->preset() == preset;
    if (presetCard->isChecked() != checked) presetCard->setChecked(checked);
  }
  if (permissionPresetSummary_) {
    if (preset == PermissionPreset::Custom) {
      const int granted = int(permissionRead_->isChecked())
          + int(permissionWrite_->isChecked()) + int(permissionCommands_->isChecked());
      permissionPresetSummary_->setText(
          QStringLiteral("Custom mix · %1 of 3 gates granted.").arg(granted));
    } else {
      permissionPresetSummary_->setText(
          QStringLiteral("Current: %1. %2").arg(presetLabel(preset), presetDescription(preset)));
    }
  }
  if (permissionRiskCard_ && permissionRiskCard_->isVisible()
      && preset == pendingPermissionPreset_) {
    pendingPermissionPreset_ = PermissionPreset::Custom;
    permissionRiskCard_->hide();
  }
  updateDirtyState();
}


QWidget *SettingsDialog::buildRemotePage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("Remote")));
  layout->addSpacing(4);
  layout->addWidget(subtitleLabel(QStringLiteral(
      "Control the background service from Telegram. Messages are received with outgoing long "
      "polling, so no port is opened to the internet.")));

  QVBoxLayout *bot = addSection(layout, QStringLiteral("Telegram bot"),
                                QStringLiteral("Create a bot with @BotFather and paste its token. "
                                               "The token is stored in the app keychain."));
  telegramTokenEdit_ = new QLineEdit(page);
  telegramTokenEdit_->setEchoMode(QLineEdit::Password);
  telegramTokenEdit_->setPlaceholderText(QStringLiteral("123456789:AA…"));
  telegramTokenEdit_->setFont(codeFont(12));
  styleField(telegramTokenEdit_);
  addSettingRow(bot, 6, QStringLiteral("Bot token"), QStringLiteral("From @BotFather."),
                telegramTokenEdit_);
  auto *tokenRow = new QWidget(page);
  auto *tokenRowLayout = new QHBoxLayout(tokenRow);
  tokenRowLayout->setContentsMargins(12, 4, 8, 8);
  tokenRowLayout->setSpacing(8);
  auto *saveToken = new QPushButton(QStringLiteral("Save token"), tokenRow);
  saveToken->setCursor(Qt::PointingHandCursor);
  auto *refresh = new QPushButton(QStringLiteral("Refresh status"), tokenRow);
  refresh->setCursor(Qt::PointingHandCursor);
  auto *test = new QPushButton(QStringLiteral("Send test message"), tokenRow);
  test->setCursor(Qt::PointingHandCursor);
  tokenRowLayout->addWidget(saveToken);
  tokenRowLayout->addWidget(refresh);
  tokenRowLayout->addWidget(test);
  tokenRowLayout->addStretch(1);
  bot->addWidget(tokenRow);
  telegramStatusLabel_ = mutedLabel(QString());
  telegramStatusLabel_->setParent(page);
  telegramStatusLabel_->setFont(uiFont(11));
  telegramStatusLabel_->setWordWrap(true);
  bot->addWidget(telegramStatusLabel_);

  connect(saveToken, &QPushButton::clicked, this, [this] {
    if (!service_ || !service_->isConnected()) {
      emit toastRequested(QStringLiteral("The background service is offline"), true);
      return;
    }
    service_->request(QStringLiteral("telegram_set_token"),
                      QJsonObject{{QStringLiteral("token"), telegramTokenEdit_->text().trimmed()}},
                      [this](bool ok, const QJsonObject &reply) {
                        if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
                          emit toastRequested(QStringLiteral("Could not save the bot token"), true);
                          return;
                        }
                        emit toastRequested(QStringLiteral("Telegram token saved"), false);
                        telegramTokenEdit_->clear();
                        rebuildTelegramChats(reply.value(QStringLiteral("result")).toObject()
                                                 .value(QStringLiteral("telegram")).toObject());
                      });
  });
  connect(refresh, &QPushButton::clicked, this, [this] { refreshTelegramStatus(); });
  connect(test, &QPushButton::clicked, this, [this] {
    if (!service_ || !service_->isConnected()) {
      emit toastRequested(QStringLiteral("The background service is offline"), true);
      return;
    }
    service_->request(QStringLiteral("telegram_test"), {}, [this](bool ok, const QJsonObject &reply) {
      if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
        const QString error = reply.value(QStringLiteral("error")).toString();
        emit toastRequested(error.isEmpty() ? QStringLiteral("Test message failed") : error, true);
        return;
      }
      emit toastRequested(QStringLiteral("Test message sent"), false);
    });
  });

  QVBoxLayout *pairing = addSection(layout, QStringLiteral("Pairing"),
                                    QStringLiteral("Generate a one-time code, then send "
                                                   "/pair CODE to your bot from the chat you want to allow."));
  auto *codeRow = new QWidget(page);
  auto *codeLayout = new QHBoxLayout(codeRow);
  codeLayout->setContentsMargins(12, 4, 8, 8);
  codeLayout->setSpacing(10);
  auto *generate = new QPushButton(QStringLiteral("Generate pairing code"), codeRow);
  generate->setCursor(Qt::PointingHandCursor);
  telegramCodeLabel_ = new QLabel(QStringLiteral("—"), codeRow);
  telegramCodeLabel_->setFont(codeFont(16));
  codeLayout->addWidget(generate);
  codeLayout->addWidget(telegramCodeLabel_);
  codeLayout->addStretch(1);
  pairing->addWidget(codeRow);
  connect(generate, &QPushButton::clicked, this, [this] {
    if (!service_ || !service_->isConnected()) {
      emit toastRequested(QStringLiteral("The background service is offline"), true);
      return;
    }
    service_->request(QStringLiteral("telegram_pair_code"), {},
                      [this](bool ok, const QJsonObject &reply) {
                        if (!ok || !reply.value(QStringLiteral("ok")).toBool()) return;
                        telegramCodeLabel_->setText(reply.value(QStringLiteral("result")).toObject()
                                                        .value(QStringLiteral("code")).toString());
                      });
  });

  QVBoxLayout *chats = addSection(layout, QStringLiteral("Allowed chats"),
                                  QStringLiteral("Only paired chat ids can run tasks or approve actions."));
  telegramChatsHost_ = new QWidget(page);
  telegramChatsLayout_ = new QVBoxLayout(telegramChatsHost_);
  telegramChatsLayout_->setContentsMargins(12, 4, 8, 8);
  telegramChatsLayout_->setSpacing(6);
  telegramChatsLayout_->addWidget(mutedLabel(QStringLiteral("No paired chats yet.")));
  chats->addWidget(telegramChatsHost_);

  layout->addStretch(1);
  QTimer::singleShot(0, this, [this] { refreshTelegramStatus(); });
  return page;
}

void SettingsDialog::refreshTelegramStatus()
{
  if (!telegramStatusLabel_) return;
  if (!service_ || !service_->isConnected()) {
    telegramStatusLabel_->setText(QStringLiteral(
        "The background service is offline — start it from the Service pill in the title bar."));
    rebuildTelegramChats(QJsonObject());
    return;
  }
  service_->request(QStringLiteral("telegram_status"), {},
                    [this](bool ok, const QJsonObject &reply) {
                      if (!ok || !reply.value(QStringLiteral("ok")).toBool()) return;
                      rebuildTelegramChats(reply.value(QStringLiteral("result")).toObject()
                                               .value(QStringLiteral("telegram")).toObject());
                    });
}

void SettingsDialog::rebuildTelegramChats(const QJsonObject &telegram)
{
  if (!telegramChatsLayout_) return;
  while (QLayoutItem *item = telegramChatsLayout_->takeAt(0)) {
    if (item->widget()) item->widget()->deleteLater();
    delete item;
  }
  const bool configured = telegram.value(QStringLiteral("configured")).toBool();
  const bool polling = telegram.value(QStringLiteral("polling")).toBool();
  if (telegramStatusLabel_) {
    telegramStatusLabel_->setText(
        !service_ || !service_->isConnected()
            ? QStringLiteral("The background service is offline — start it from the Service pill in the title bar.")
            : configured ? (polling ? QStringLiteral("Telegram connector running (long polling).")
                                    : QStringLiteral("Bot token saved; the connector is not polling."))
                         : QStringLiteral("Add a bot token to enable Telegram."));
  }
  if (telegramCodeLabel_) {
    const QString code = telegram.value(QStringLiteral("pairing_code")).toString();
    telegramCodeLabel_->setText(code.isEmpty() ? QStringLiteral("—") : code);
  }
  const QJsonArray chats = telegram.value(QStringLiteral("chats")).toArray();
  if (chats.isEmpty()) {
    telegramChatsLayout_->addWidget(mutedLabel(QStringLiteral("No paired chats yet.")));
    return;
  }
  for (const QJsonValue &value : chats) {
    const QJsonObject chat = value.toObject();
    const QString chatId = chat.value(QStringLiteral("chat_id")).toString();
    auto *row = new QWidget(telegramChatsHost_);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    auto *label = new QLabel(QStringLiteral("%1  (%2)")
                                 .arg(chat.value(QStringLiteral("label")).toString(),
                                      chatId), row);
    label->setFont(uiFont(12));
    rowLayout->addWidget(label, 1);
    auto *revoke = new QPushButton(QStringLiteral("Revoke"), row);
    revoke->setCursor(Qt::PointingHandCursor);
    connect(revoke, &QPushButton::clicked, this, [this, chatId] {
      if (!service_ || !service_->isConnected()) return;
      service_->request(QStringLiteral("telegram_revoke"),
                        QJsonObject{{QStringLiteral("chat_id"), chatId}},
                        [this](bool ok, const QJsonObject &reply) {
                          if (!ok) return;
                          rebuildTelegramChats(reply.value(QStringLiteral("result")).toObject()
                                                   .value(QStringLiteral("telegram")).toObject());
                        });
    });
    rowLayout->addWidget(revoke);
    telegramChatsLayout_->addWidget(row);
  }
}

namespace {

QString integrationPlatformTitle(const QString &platform)
{
  if (platform == QStringLiteral("telegram")) return QStringLiteral("Telegram");
  if (platform == QStringLiteral("slack")) return QStringLiteral("Slack");
  if (platform == QStringLiteral("discord")) return QStringLiteral("Discord");
  if (platform == QStringLiteral("arattai")) return QStringLiteral("Arattai");
  return platform;
}

QString integrationPlatformDescription(const QString &platform)
{
  if (platform == QStringLiteral("telegram"))
    return QStringLiteral("Create a bot with @BotFather, pair a chat with a one-time code, then run tasks and approve actions from Telegram.");
  if (platform == QStringLiteral("slack"))
    return QStringLiteral("Connect a Slack bot with a bot token and channel IDs. LazyCode polls channels for /run, /status and /stop commands.");
  if (platform == QStringLiteral("discord"))
    return QStringLiteral("Connect a Discord bot with a bot token and channel IDs. Enable Message Content Intent so commands and replies work.");
  if (platform == QStringLiteral("arattai"))
    return QStringLiteral("Connect Arattai using an access token or client credentials and channel IDs. Official channels are broadcast destinations.");
  return QString();
}

QString integrationPlatformShortDescription(const QString &platform)
{
  if (platform == QStringLiteral("telegram"))
    return QStringLiteral("BotFather token, one-time chat pairing and chat commands.");
  if (platform == QStringLiteral("slack"))
    return QStringLiteral("Bot token and channel IDs for /run and replies.");
  if (platform == QStringLiteral("discord"))
    return QStringLiteral("Bot token and channel IDs with Message Content Intent.");
  if (platform == QStringLiteral("arattai"))
    return QStringLiteral("Access token or client credentials plus channel IDs.");
  return QString();
}

QString integrationPlatformLogo(const QString &platform)
{
  if (platform == QStringLiteral("telegram")) return QStringLiteral(":/resources/integrations/telegram.svg");
  if (platform == QStringLiteral("slack")) return QStringLiteral(":/resources/integrations/slack.svg");
  if (platform == QStringLiteral("discord")) return QStringLiteral(":/resources/integrations/discord.svg");
  if (platform == QStringLiteral("arattai")) return QStringLiteral(":/resources/integrations/arattai.svg");
  return QString();
}

QPixmap integrationLogoPixmap(const QString &platform, int size)
{
  const QPixmap source(integrationPlatformLogo(platform));
  if (source.isNull()) return QPixmap();
  return source.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

QString integrationDefaultStarter()
{
  return QStringLiteral("LazyCode is connected and ready to help.");
}

QStringList integrationChannelList(const QJsonValue &value)
{
  QStringList out;
  if (value.isArray()) {
    for (const QJsonValue &item : value.toArray()) {
      const QString text = item.toString().trimmed();
      if (!text.isEmpty() && !out.contains(text)) out << text;
    }
  } else if (value.isString()) {
    for (const QString &part : value.toString().split(QRegularExpression(QStringLiteral("[,;\\s]+")),
                                                       Qt::SkipEmptyParts)) {
      const QString text = part.trimmed();
      if (!text.isEmpty() && !out.contains(text)) out << text;
    }
  }
  return out;
}

QString integrationBotStatusText(const QJsonObject &bot)
{
  const bool enabled = bot.value(QStringLiteral("enabled")).toBool(true);
  const bool configured = bot.value(QStringLiteral("configured")).toBool(false);
  const bool verified = bot.value(QStringLiteral("verified")).toBool(false);
  if (!enabled) return QStringLiteral("Paused");
  if (bot.value(QStringLiteral("connected")).toBool(false)) return QStringLiteral("Connected");
  if (!configured) return QStringLiteral("Needs setup");
  if (!verified) return QStringLiteral("Not verified");
  return QStringLiteral("Disconnected");
}

QString integrationBotMetaText(const QJsonObject &bot)
{
  const QString platform = bot.value(QStringLiteral("platform")).toString();
  QStringList parts;
  if (platform == QStringLiteral("telegram")) {
    QStringList labels;
    for (const QJsonValue &value : bot.value(QStringLiteral("chats")).toArray()) {
      const QJsonObject row = value.toObject();
      const QString label = row.value(QStringLiteral("label")).toString();
      const QString id = row.value(QStringLiteral("chat_id")).toString();
      labels << (label.isEmpty() ? id : label);
    }
    parts << (labels.isEmpty() ? QStringLiteral("No paired chats yet")
                               : QStringLiteral("Chats: %1").arg(labels.join(QStringLiteral(", "))));
  } else {
    const QStringList channels = integrationChannelList(bot.value(QStringLiteral("channels")));
    parts << (channels.isEmpty() ? QStringLiteral("No channels configured")
                                 : QStringLiteral("Channels: %1").arg(channels.join(QStringLiteral(", "))));
  }
  const QString starter = bot.value(QStringLiteral("starter_message")).toString();
  if (!starter.isEmpty())
    parts << QStringLiteral("Starter: %1").arg(starter.left(72) + (starter.size() > 72 ? QStringLiteral("…") : QString()));
  const QString error = bot.value(QStringLiteral("last_error")).toString();
  if (!error.isEmpty()) parts << QStringLiteral("Last error: %1").arg(error.left(120));
  return parts.join(QStringLiteral(" · "));
}

QString integrationAssistantContextPrompt(const QString &prompt, const QJsonArray &bots,
                                          const QString &platform, bool serviceConnected)
{
  QString out = QStringLiteral("I'm working in Settings → Integrations in LazyCode.\n");
  out += QStringLiteral("Background service connected: %1\n").arg(serviceConnected ? QStringLiteral("yes")
                                                                                   : QStringLiteral("no"));
  if (!platform.isEmpty()) out += QStringLiteral("Focused app: %1\n").arg(platform);
  out += QStringLiteral("Current bots JSON:\n%1\n\nUser request:\n%2")
             .arg(QString::fromUtf8(QJsonDocument(bots).toJson(QJsonDocument::Compact)), prompt);
  return out;
}

} // namespace

QWidget *SettingsDialog::buildIntegrationsPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("Integrations")));
  layout->addSpacing(4);
  layout->addWidget(subtitleLabel(QStringLiteral(
      "Connect messaging bots so you can start tasks, check progress and approve actions from chat. "
      "All connectors use outbound HTTPS only — no port is opened to the internet.")));
  integrationsServiceStatus_ = mutedLabel(QString());
  integrationsServiceStatus_->setObjectName(QStringLiteral("integrationsServiceStatus"));
  integrationsServiceStatus_->setWordWrap(true);
  layout->addWidget(integrationsServiceStatus_);
  layout->addSpacing(10);

  integrationsStack_ = new QStackedWidget(page);
  integrationsStack_->setObjectName(QStringLiteral("integrationsStack"));
  integrationsStack_->setStyleSheet(QStringLiteral("QStackedWidget#integrationsStack{background:transparent;border:0;}"));
  layout->addWidget(integrationsStack_, 1);

  // ---------------------------------------------------------- launcher page
  integrationsLauncherPage_ = new QWidget(integrationsStack_);
  integrationsLauncherPage_->setObjectName(QStringLiteral("integrationsLauncherPage"));
  auto *launcherLayout = new QVBoxLayout(integrationsLauncherPage_);
  launcherLayout->setContentsMargins(0, 0, 0, 0);
  launcherLayout->setSpacing(12);
  integrationsSummaryLabel_ = mutedLabel(QString());
  integrationsSummaryLabel_->setObjectName(QStringLiteral("integrationsSummary"));
  launcherLayout->addWidget(integrationsSummaryLabel_);
  auto *appGrid = new QGridLayout;
  appGrid->setContentsMargins(0, 0, 0, 0);
  appGrid->setHorizontalSpacing(12);
  appGrid->setVerticalSpacing(12);
  const QStringList platforms{QStringLiteral("telegram"), QStringLiteral("slack"),
                              QStringLiteral("discord"), QStringLiteral("arattai")};
  for (int i = 0; i < platforms.size(); ++i) {
    const QString platform = platforms.at(i);
    auto *card = new IntegrationAppCard(platform, integrationPlatformTitle(platform),
                                        integrationPlatformShortDescription(platform),
                                        integrationPlatformLogo(platform), integrationsLauncherPage_);
    card->setState(0, 0, QStringLiteral("Not connected"));
    connect(card, &QPushButton::clicked, this, [this, platform] { openIntegrationApp(platform); });
    appGrid->addWidget(card, i / 2, i % 2);
    integrationAppCards_.insert(platform, card);
  }
  launcherLayout->addLayout(appGrid);
  auto *assistantEntry = new QPushButton(integrationsLauncherPage_);
  assistantEntry->setObjectName(QStringLiteral("integrationAssistantEntry"));
  assistantEntry->setCursor(Qt::PointingHandCursor);
  assistantEntry->setMinimumHeight(62);
  assistantEntry->setIcon(QIcon(iconPixmap(QStringLiteral("sparkles"), 18, theme().violet, devicePixelRatioF())));
  assistantEntry->setText(QStringLiteral("  AI setup assistant  ·  Chat with any model to debug, fix or set up a connection"));
  assistantEntry->setFont(uiFont(13, QFont::DemiBold));
  assistantEntry->setStyleSheet(QStringLiteral(
      "QPushButton{text-align:left;padding:14px 16px;border-radius:12px;}"));
  connect(assistantEntry, &QPushButton::clicked, this, [this] { openIntegrationAssistant(); });
  launcherLayout->addWidget(assistantEntry);
  launcherLayout->addStretch(1);
  integrationsStack_->addWidget(integrationsLauncherPage_);

  // --------------------------------------------------------------- app page
  integrationsAppPage_ = new QWidget(integrationsStack_);
  integrationsAppPage_->setObjectName(QStringLiteral("integrationsAppPage"));
  auto *appLayout = new QVBoxLayout(integrationsAppPage_);
  appLayout->setContentsMargins(0, 0, 0, 0);
  appLayout->setSpacing(10);
  auto *appTopRow = new QHBoxLayout;
  appTopRow->setContentsMargins(0, 0, 0, 0);
  appTopRow->setSpacing(8);
  integrationBackToApps_ = new QPushButton(QStringLiteral("← All apps"), integrationsAppPage_);
  integrationBackToApps_->setObjectName(QStringLiteral("integrationBackToApps"));
  integrationBackToApps_->setCursor(Qt::PointingHandCursor);
  connect(integrationBackToApps_, &QPushButton::clicked, this, [this] {
    if (integrationsStack_ && integrationsLauncherPage_) {
      integrationsStack_->setCurrentWidget(integrationsLauncherPage_);
      animateIntegrationPage(integrationsLauncherPage_);
    }
    refreshIntegrationsStatus();
  });
  appTopRow->addWidget(integrationBackToApps_);
  appTopRow->addStretch(1);
  integrationAppAssistantButton_ = new QPushButton(QStringLiteral("Ask AI"), integrationsAppPage_);
  integrationAppAssistantButton_->setObjectName(QStringLiteral("integrationAppAssistant"));
  integrationAppAssistantButton_->setCursor(Qt::PointingHandCursor);
  connect(integrationAppAssistantButton_, &QPushButton::clicked, this, [this] {
    openIntegrationAssistant(integrationAppPlatform_);
  });
  appTopRow->addWidget(integrationAppAssistantButton_);
  appLayout->addLayout(appTopRow);
  auto *appHeader = new QHBoxLayout;
  appHeader->setContentsMargins(0, 0, 0, 0);
  appHeader->setSpacing(12);
  integrationAppLogo_ = new QLabel(integrationsAppPage_);
  integrationAppLogo_->setObjectName(QStringLiteral("integrationAppLogo"));
  integrationAppLogo_->setFixedSize(56, 56);
  integrationAppLogo_->setAlignment(Qt::AlignCenter);
  appHeader->addWidget(integrationAppLogo_);
  auto *appHeaderCopy = new QVBoxLayout;
  appHeaderCopy->setContentsMargins(0, 0, 0, 0);
  appHeaderCopy->setSpacing(2);
  integrationAppTitle_ = new QLabel(integrationsAppPage_);
  integrationAppTitle_->setObjectName(QStringLiteral("integrationAppTitle"));
  integrationAppTitle_->setFont(uiFont(19, QFont::DemiBold));
  integrationAppSubtitle_ = mutedLabel(QString());
  integrationAppSubtitle_->setObjectName(QStringLiteral("integrationAppSubtitle"));
  appHeaderCopy->addWidget(integrationAppTitle_);
  appHeaderCopy->addWidget(integrationAppSubtitle_);
  appHeader->addLayout(appHeaderCopy, 1);
  integrationAddBotButton_ = new QPushButton(QStringLiteral("Add bot"), integrationsAppPage_);
  integrationAddBotButton_->setObjectName(QStringLiteral("integrationAddBot"));
  integrationAddBotButton_->setProperty("role", QStringLiteral("primary"));
  integrationAddBotButton_->setCursor(Qt::PointingHandCursor);
  connect(integrationAddBotButton_, &QPushButton::clicked, this, [this] {
    openIntegrationWizard(integrationAppPlatform_);
  });
  appHeader->addWidget(integrationAddBotButton_, 0, Qt::AlignVCenter);
  appLayout->addLayout(appHeader);
  appLayout->addSpacing(2);
  integrationBotsHost_ = new QWidget(integrationsAppPage_);
  integrationBotsHost_->setObjectName(QStringLiteral("integrationBotsHost"));
  integrationBotsLayout_ = new QVBoxLayout(integrationBotsHost_);
  integrationBotsLayout_->setContentsMargins(0, 0, 0, 0);
  integrationBotsLayout_->setSpacing(8);
  integrationBotsLayout_->addStretch(1);
  appLayout->addWidget(integrationBotsHost_);
  appLayout->addStretch(1);
  integrationsStack_->addWidget(integrationsAppPage_);

  // ------------------------------------------------------------ wizard page
  integrationsWizardPage_ = new QWidget(integrationsStack_);
  integrationsWizardPage_->setObjectName(QStringLiteral("integrationsWizardPage"));
  auto *wizardLayout = new QVBoxLayout(integrationsWizardPage_);
  wizardLayout->setContentsMargins(0, 0, 0, 0);
  wizardLayout->setSpacing(10);
  integrationWizardHeader_ = new QLabel(integrationsWizardPage_);
  integrationWizardHeader_->setObjectName(QStringLiteral("integrationWizardHeader"));
  integrationWizardHeader_->setFont(uiFont(20, QFont::DemiBold));
  wizardLayout->addWidget(integrationWizardHeader_);
  integrationWizardProgress_ = new IntegrationWizardProgress(integrationsWizardPage_);
  wizardLayout->addWidget(integrationWizardProgress_);
  auto *wizardContentHost = new QWidget(integrationsWizardPage_);
  wizardContentHost->setObjectName(QStringLiteral("integrationWizardContentHost"));
  auto *wizardContentLayout = new QVBoxLayout(wizardContentHost);
  wizardContentLayout->setContentsMargins(0, 0, 0, 0);
  wizardContentLayout->setSpacing(8);
  integrationWizardSteps_ = new QStackedWidget(wizardContentHost);
  integrationWizardSteps_->setObjectName(QStringLiteral("integrationWizardSteps"));
  integrationWizardSteps_->setStyleSheet(QStringLiteral("QStackedWidget#integrationWizardSteps{background:transparent;border:0;}"));

  // Step 1: details
  auto *detailsPage = new QWidget(integrationWizardSteps_);
  detailsPage->setObjectName(QStringLiteral("integrationWizardDetailsPage"));
  auto *detailsLayout = new QVBoxLayout(detailsPage);
  detailsLayout->setContentsMargins(0, 0, 0, 0);
  detailsLayout->setSpacing(4);
  integrationWizardStepTitle_ = new QLabel(detailsPage);
  integrationWizardStepTitle_->setObjectName(QStringLiteral("integrationWizardStepTitle"));
  integrationWizardStepTitle_->setFont(uiFont(16, QFont::DemiBold));
  integrationWizardStepSubtitle_ = mutedLabel(QString());
  integrationWizardStepSubtitle_->setObjectName(QStringLiteral("integrationWizardStepSubtitle"));
  detailsLayout->addWidget(integrationWizardStepTitle_);
  detailsLayout->addWidget(integrationWizardStepSubtitle_);
  detailsLayout->addSpacing(4);
  auto *formLayout = new QVBoxLayout;
  formLayout->setContentsMargins(0, 0, 0, 0);
  formLayout->setSpacing(0);
  const auto makeWizardRow = [&](const QString &title, const QString &hint, QWidget *control,
                                 QLabel **titleOut = nullptr, QLabel **hintOut = nullptr) {
    auto *row = new QWidget(detailsPage);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 9, 0, 9);
    rowLayout->setSpacing(20);
    auto *copy = new QVBoxLayout;
    copy->setContentsMargins(0, 0, 0, 0);
    copy->setSpacing(1);
    auto *titleLabel = new QLabel(title, row);
    titleLabel->setFont(uiFont(13));
    titleLabel->setTextFormat(Qt::PlainText);
    auto *hintLabel = mutedLabel(hint);
    hintLabel->setParent(row);
    hintLabel->setFont(uiFont(11));
    hintLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    hintLabel->setMinimumWidth(0);
    copy->addWidget(titleLabel);
    copy->addWidget(hintLabel);
    rowLayout->addLayout(copy, 1);
    if (control) {
      control->setParent(row);
      control->setFixedWidth(kFieldWidth);
      rowLayout->addWidget(control, 0, Qt::AlignVCenter);
    }
    if (titleOut) *titleOut = titleLabel;
    if (hintOut) *hintOut = hintLabel;
    formLayout->addWidget(row);
    return row;
  };
  integrationWizardNameEdit_ = new QLineEdit(detailsPage);
  integrationWizardNameEdit_->setObjectName(QStringLiteral("integrationWizardName"));
  integrationWizardNameEdit_->setFont(uiFont(12));
  integrationWizardNameEdit_->setPlaceholderText(QStringLiteral("e.g. Support bot"));
  styleField(integrationWizardNameEdit_);
  makeWizardRow(QStringLiteral("Bot name"), QStringLiteral("A friendly name to tell multiple bots apart."),
                integrationWizardNameEdit_);
  integrationWizardTokenEdit_ = new QLineEdit(detailsPage);
  integrationWizardTokenEdit_->setObjectName(QStringLiteral("integrationWizardToken"));
  integrationWizardTokenEdit_->setEchoMode(QLineEdit::Password);
  integrationWizardTokenEdit_->setFont(codeFont(12));
  styleField(integrationWizardTokenEdit_);
  integrationWizardTokenRow_ = makeWizardRow(QStringLiteral("Bot token"),
                                             QStringLiteral("Stored in the app keychain."),
                                             integrationWizardTokenEdit_,
                                             &integrationWizardTokenTitle_,
                                             &integrationWizardTokenHint_);
  integrationWizardChannelsEdit_ = new QLineEdit(detailsPage);
  integrationWizardChannelsEdit_->setObjectName(QStringLiteral("integrationWizardChannels"));
  integrationWizardChannelsEdit_->setFont(codeFont(12));
  styleField(integrationWizardChannelsEdit_);
  integrationWizardChannelsRow_ = makeWizardRow(QStringLiteral("Channel IDs"),
                                                QStringLiteral("Comma-separated channel IDs."),
                                                integrationWizardChannelsEdit_,
                                                &integrationWizardChannelsTitle_,
                                                &integrationWizardChannelsHint_);
  integrationWizardClientIdEdit_ = new QLineEdit(detailsPage);
  integrationWizardClientIdEdit_->setObjectName(QStringLiteral("integrationWizardClientId"));
  integrationWizardClientIdEdit_->setFont(codeFont(12));
  styleField(integrationWizardClientIdEdit_);
  integrationWizardClientIdRow_ = makeWizardRow(
      QStringLiteral("Client ID"),
      QStringLiteral("Used with the client secret to refresh Arattai access tokens automatically."),
      integrationWizardClientIdEdit_);
  integrationWizardClientSecretEdit_ = new QLineEdit(detailsPage);
  integrationWizardClientSecretEdit_->setObjectName(QStringLiteral("integrationWizardClientSecret"));
  integrationWizardClientSecretEdit_->setEchoMode(QLineEdit::Password);
  integrationWizardClientSecretEdit_->setFont(codeFont(12));
  styleField(integrationWizardClientSecretEdit_);
  integrationWizardClientSecretRow_ = makeWizardRow(QStringLiteral("Client secret"),
                                                    QStringLiteral("Stored in the app keychain."),
                                                    integrationWizardClientSecretEdit_);
  integrationWizardStarterEdit_ = new QLineEdit(detailsPage);
  integrationWizardStarterEdit_->setObjectName(QStringLiteral("integrationWizardStarter"));
  integrationWizardStarterEdit_->setFont(uiFont(12));
  integrationWizardStarterEdit_->setText(integrationDefaultStarter());
  styleField(integrationWizardStarterEdit_);
  makeWizardRow(QStringLiteral("Starter message"),
                QStringLiteral("Sent once to verify the connection and say hello."),
                integrationWizardStarterEdit_);
  detailsLayout->addLayout(formLayout);
  integrationWizardError_ = errorLabel();
  integrationWizardError_->setObjectName(QStringLiteral("integrationWizardError"));
  integrationWizardError_->hide();
  detailsLayout->addWidget(integrationWizardError_);
  detailsLayout->addStretch(1);
  integrationWizardSteps_->addWidget(detailsPage);

  // Step 2: verify
  auto *verifyPage = new QWidget(integrationWizardSteps_);
  verifyPage->setObjectName(QStringLiteral("integrationWizardVerifyPage"));
  auto *verifyLayout = new QVBoxLayout(verifyPage);
  verifyLayout->setContentsMargins(0, 0, 0, 0);
  verifyLayout->setSpacing(12);
  integrationWizardSummary_ = new QLabel(verifyPage);
  integrationWizardSummary_->setObjectName(QStringLiteral("integrationWizardSummary"));
  integrationWizardSummary_->setFont(uiFont(13));
  integrationWizardSummary_->setWordWrap(true);
  integrationWizardSummary_->setTextFormat(Qt::PlainText);
  verifyLayout->addWidget(integrationWizardSummary_);
  auto *verifyStatusRow = new QHBoxLayout;
  verifyStatusRow->setContentsMargins(0, 4, 0, 4);
  verifyStatusRow->setSpacing(10);
  integrationWizardSpinner_ = new IntegrationSpinner(verifyPage);
  integrationWizardSpinner_->hide();
  verifyStatusRow->addWidget(integrationWizardSpinner_);
  integrationWizardVerifyStatus_ = new QLabel(QStringLiteral("Ready to verify."), verifyPage);
  integrationWizardVerifyStatus_->setObjectName(QStringLiteral("integrationWizardVerifyStatus"));
  integrationWizardVerifyStatus_->setFont(uiFont(13, QFont::Medium));
  integrationWizardVerifyStatus_->setWordWrap(true);
  integrationWizardVerifyStatus_->setTextFormat(Qt::PlainText);
  verifyStatusRow->addWidget(integrationWizardVerifyStatus_, 1);
  verifyLayout->addLayout(verifyStatusRow);
  integrationWizardPairingBox_ = new QFrame(verifyPage);
  integrationWizardPairingBox_->setObjectName(QStringLiteral("integrationWizardPairingBox"));
  integrationWizardPairingBox_->setStyleSheet(QStringLiteral(
      "QFrame#integrationWizardPairingBox{background:rgba(128,128,128,22);border:1px solid rgba(128,128,128,60);border-radius:12px;}"));
  auto *pairingLayout = new QVBoxLayout(integrationWizardPairingBox_);
  pairingLayout->setContentsMargins(16, 12, 16, 14);
  pairingLayout->setSpacing(6);
  auto *pairingTitle = mutedLabel(QStringLiteral("Telegram pairing code"));
  pairingLayout->addWidget(pairingTitle);
  integrationWizardPairingCode_ = new QLabel(QStringLiteral("------"), integrationWizardPairingBox_);
  integrationWizardPairingCode_->setObjectName(QStringLiteral("integrationWizardPairingCode"));
  integrationWizardPairingCode_->setFont(codeFont(28));
  integrationWizardPairingCode_->setAlignment(Qt::AlignCenter);
  integrationWizardPairingCode_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  pairingLayout->addWidget(integrationWizardPairingCode_);
  integrationWizardPairingHint_ = mutedLabel(QStringLiteral(
      "Open Telegram and send /pair CODE to your bot. This screen will continue automatically once paired."));
  integrationWizardPairingHint_->setObjectName(QStringLiteral("integrationWizardPairingHint"));
  integrationWizardPairingHint_->setAlignment(Qt::AlignCenter);
  pairingLayout->addWidget(integrationWizardPairingHint_);
  integrationWizardPairingBox_->hide();
  verifyLayout->addWidget(integrationWizardPairingBox_);
  integrationWizardVerifyError_ = errorLabel();
  integrationWizardVerifyError_->setObjectName(QStringLiteral("integrationWizardVerifyError"));
  integrationWizardVerifyError_->hide();
  verifyLayout->addWidget(integrationWizardVerifyError_);
  verifyLayout->addStretch(1);
  integrationWizardSteps_->addWidget(verifyPage);

  // Step 3: success
  auto *successPage = new QWidget(integrationWizardSteps_);
  successPage->setObjectName(QStringLiteral("integrationWizardSuccessPage"));
  auto *successLayout = new QVBoxLayout(successPage);
  successLayout->setContentsMargins(0, 14, 0, 0);
  successLayout->setSpacing(8);
  successLayout->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
  integrationSuccessTick_ = new AnimatedCheckWidget(successPage);
  successLayout->addWidget(integrationSuccessTick_, 0, Qt::AlignHCenter);
  integrationSuccessTitle_ = new QLabel(QStringLiteral("Successfully connected"), successPage);
  integrationSuccessTitle_->setObjectName(QStringLiteral("integrationSuccessTitle"));
  integrationSuccessTitle_->setFont(uiFont(20, QFont::DemiBold));
  integrationSuccessTitle_->setAlignment(Qt::AlignCenter);
  successLayout->addWidget(integrationSuccessTitle_);
  integrationSuccessSubtitle_ = mutedLabel(QString());
  integrationSuccessSubtitle_->setParent(successPage);
  integrationSuccessSubtitle_->setObjectName(QStringLiteral("integrationSuccessSubtitle"));
  integrationSuccessSubtitle_->setAlignment(Qt::AlignCenter);
  successLayout->addWidget(integrationSuccessSubtitle_);
  auto *starterCard = new QFrame(successPage);
  starterCard->setObjectName(QStringLiteral("integrationSuccessStarterCard"));
  starterCard->setStyleSheet(QStringLiteral(
      "QFrame#integrationSuccessStarterCard{background:rgba(128,128,128,20);border:1px solid rgba(128,128,128,55);border-radius:12px;}"));
  starterCard->setMaximumWidth(520);
  auto *starterLayout = new QVBoxLayout(starterCard);
  starterLayout->setContentsMargins(14, 10, 14, 12);
  starterLayout->setSpacing(4);
  starterLayout->addWidget(mutedLabel(QStringLiteral("Starter message sent")));
  integrationSuccessStarter_ = new QLabel(starterCard);
  integrationSuccessStarter_->setObjectName(QStringLiteral("integrationSuccessStarter"));
  integrationSuccessStarter_->setFont(uiFont(13));
  integrationSuccessStarter_->setWordWrap(true);
  integrationSuccessStarter_->setTextFormat(Qt::PlainText);
  integrationSuccessStarter_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  starterLayout->addWidget(integrationSuccessStarter_);
  successLayout->addWidget(starterCard, 0, Qt::AlignHCenter);
  auto *successButtons = new QHBoxLayout;
  successButtons->setContentsMargins(0, 8, 0, 0);
  successButtons->setSpacing(8);
  integrationSuccessAddAnother_ = new QPushButton(QStringLiteral("Add another bot"), successPage);
  integrationSuccessAddAnother_->setObjectName(QStringLiteral("integrationSuccessAddAnother"));
  integrationSuccessAddAnother_->setCursor(Qt::PointingHandCursor);
  integrationSuccessDone_ = new QPushButton(QStringLiteral("Done"), successPage);
  integrationSuccessDone_->setObjectName(QStringLiteral("integrationSuccessDone"));
  integrationSuccessDone_->setProperty("role", QStringLiteral("primary"));
  integrationSuccessDone_->setCursor(Qt::PointingHandCursor);
  successButtons->addWidget(integrationSuccessAddAnother_);
  successButtons->addWidget(integrationSuccessDone_);
  successLayout->addLayout(successButtons);
  successLayout->addStretch(1);
  integrationWizardSteps_->addWidget(successPage);
  connect(integrationSuccessDone_, &QPushButton::clicked, this, [this] {
    openIntegrationApp(integrationWizardPlatform_);
  });
  connect(integrationSuccessAddAnother_, &QPushButton::clicked, this, [this] {
    openIntegrationWizard(integrationWizardPlatform_);
  });
  wizardContentLayout->addWidget(integrationWizardSteps_);
  wizardLayout->addWidget(wizardContentHost);
  integrationWizardNav_ = new QWidget(integrationsWizardPage_);
  integrationWizardNav_->setObjectName(QStringLiteral("integrationWizardNav"));
  auto *wizardNavLayout = new QHBoxLayout(integrationWizardNav_);
  wizardNavLayout->setContentsMargins(0, 6, 0, 0);
  wizardNavLayout->setSpacing(8);
  integrationWizardBackButton_ = new QPushButton(QStringLiteral("Back"), integrationWizardNav_);
  integrationWizardBackButton_->setObjectName(QStringLiteral("integrationWizardBack"));
  integrationWizardBackButton_->setCursor(Qt::PointingHandCursor);
  integrationWizardNextButton_ = new QPushButton(QStringLiteral("Next"), integrationWizardNav_);
  integrationWizardNextButton_->setObjectName(QStringLiteral("integrationWizardNext"));
  integrationWizardNextButton_->setProperty("role", QStringLiteral("primary"));
  integrationWizardNextButton_->setCursor(Qt::PointingHandCursor);
  wizardNavLayout->addWidget(integrationWizardBackButton_);
  wizardNavLayout->addStretch(1);
  wizardNavLayout->addWidget(integrationWizardNextButton_);
  wizardLayout->addWidget(integrationWizardNav_);
  wizardLayout->addStretch(1);
  connect(integrationWizardBackButton_, &QPushButton::clicked, this, [this] {
    const int step = integrationWizardSteps_ ? integrationWizardSteps_->currentIndex() : 0;
    if (step == 0) {
      cancelIntegrationVerification();
      openIntegrationApp(integrationWizardPlatform_);
    } else if (step == 1) {
      cancelIntegrationVerification();
      setIntegrationWizardStep(0, true);
    } else {
      cancelIntegrationVerification();
      openIntegrationApp(integrationWizardPlatform_);
    }
  });
  connect(integrationWizardNextButton_, &QPushButton::clicked, this, [this] {
    const int step = integrationWizardSteps_ ? integrationWizardSteps_->currentIndex() : 0;
    if (step == 0) {
      QString error;
      if (!validateIntegrationWizardFields(&error)) {
        if (integrationWizardError_) {
          integrationWizardError_->setText(error);
          integrationWizardError_->show();
        }
        return;
      }
      if (integrationWizardError_) integrationWizardError_->hide();
      setIntegrationWizardStep(1, true);
    } else if (step == 1) {
      startIntegrationVerification();
    }
  });
  integrationsStack_->addWidget(integrationsWizardPage_);

  // --------------------------------------------------------- assistant page
  integrationsAssistantPage_ = new QWidget(integrationsStack_);
  integrationsAssistantPage_->setObjectName(QStringLiteral("integrationsAssistantPage"));
  auto *assistantLayout = new QVBoxLayout(integrationsAssistantPage_);
  assistantLayout->setContentsMargins(0, 0, 0, 0);
  assistantLayout->setSpacing(10);
  auto *assistantTop = new QHBoxLayout;
  assistantTop->setContentsMargins(0, 0, 0, 0);
  integrationAssistantBack_ = new QPushButton(QStringLiteral("← Integrations"), integrationsAssistantPage_);
  integrationAssistantBack_->setObjectName(QStringLiteral("integrationAssistantBack"));
  integrationAssistantBack_->setCursor(Qt::PointingHandCursor);
  connect(integrationAssistantBack_, &QPushButton::clicked, this, [this] {
    if (integrationsStack_ && integrationsLauncherPage_) {
      integrationsStack_->setCurrentWidget(integrationsLauncherPage_);
      animateIntegrationPage(integrationsLauncherPage_);
    }
  });
  assistantTop->addWidget(integrationAssistantBack_);
  assistantTop->addStretch(1);
  assistantLayout->addLayout(assistantTop);
  auto *assistantTitle = new QLabel(QStringLiteral("AI setup assistant"), integrationsAssistantPage_);
  assistantTitle->setFont(uiFont(20, QFont::DemiBold));
  assistantLayout->addWidget(assistantTitle);
  assistantLayout->addWidget(subtitleLabel(QStringLiteral(
      "Chat with any model to debug, fix or set up a connection. The assistant can inspect bots, "
      "verify credentials, send a starter message, test, pause and remove bots. For CLI engines it "
      "hands off to the main chat so the full engine is available.")));
  auto *assistantControls = new QHBoxLayout;
  assistantControls->setContentsMargins(0, 0, 0, 0);
  assistantControls->setSpacing(8);
  auto *modelLabel = mutedLabel(QStringLiteral("Model"));
  assistantControls->addWidget(modelLabel);
  integrationAssistantModelCombo_ = new QComboBox(integrationsAssistantPage_);
  integrationAssistantModelCombo_->setObjectName(QStringLiteral("integrationAssistantModel"));
  integrationAssistantModelCombo_->setMinimumWidth(250);
  assistantControls->addWidget(integrationAssistantModelCombo_);
  integrationAssistantOpenChat_ = new QPushButton(QStringLiteral("Open in main chat"), integrationsAssistantPage_);
  integrationAssistantOpenChat_->setObjectName(QStringLiteral("integrationAssistantOpenChat"));
  integrationAssistantOpenChat_->setCursor(Qt::PointingHandCursor);
  assistantControls->addWidget(integrationAssistantOpenChat_);
  assistantControls->addStretch(1);
  assistantLayout->addLayout(assistantControls);
  auto *quickRow = new QHBoxLayout;
  quickRow->setContentsMargins(0, 0, 0, 0);
  quickRow->setSpacing(8);
  integrationAssistantQuickDebug_ = new QPushButton(QStringLiteral("Debug connections"), integrationsAssistantPage_);
  integrationAssistantQuickDebug_->setObjectName(QStringLiteral("integrationAssistantQuickDebug"));
  integrationAssistantQuickDebug_->setCursor(Qt::PointingHandCursor);
  integrationAssistantQuickSetup_ = new QPushButton(QStringLiteral("Set up a bot"), integrationsAssistantPage_);
  integrationAssistantQuickSetup_->setObjectName(QStringLiteral("integrationAssistantQuickSetup"));
  integrationAssistantQuickSetup_->setCursor(Qt::PointingHandCursor);
  quickRow->addWidget(integrationAssistantQuickDebug_);
  quickRow->addWidget(integrationAssistantQuickSetup_);
  quickRow->addStretch(1);
  assistantLayout->addLayout(quickRow);
  integrationAssistantTranscript_ = new QTextBrowser(integrationsAssistantPage_);
  integrationAssistantTranscript_->setObjectName(QStringLiteral("integrationAssistantTranscript"));
  integrationAssistantTranscript_->setOpenExternalLinks(false);
  integrationAssistantTranscript_->setMinimumHeight(260);
  integrationAssistantTranscript_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  integrationAssistantTranscript_->setFont(uiFont(12));
  integrationAssistantTranscript_->setPlaceholderText(
      QStringLiteral("Ask the assistant to check your bots, debug an error, or connect a new bot…"));
  assistantLayout->addWidget(integrationAssistantTranscript_, 1);
  integrationAssistantStatus_ = mutedLabel(QString());
  integrationAssistantStatus_->setObjectName(QStringLiteral("integrationAssistantStatus"));
  assistantLayout->addWidget(integrationAssistantStatus_);
  auto *assistantInputRow = new QHBoxLayout;
  assistantInputRow->setContentsMargins(0, 0, 0, 0);
  assistantInputRow->setSpacing(8);
  integrationAssistantInput_ = new QLineEdit(integrationsAssistantPage_);
  integrationAssistantInput_->setObjectName(QStringLiteral("integrationAssistantInput"));
  integrationAssistantInput_->setPlaceholderText(
      QStringLiteral("e.g. My Slack token is failing — check it and reconnect"));
  integrationAssistantInput_->setFont(uiFont(12));
  styleField(integrationAssistantInput_);
  integrationAssistantSend_ = new QPushButton(QStringLiteral("Send"), integrationsAssistantPage_);
  integrationAssistantSend_->setObjectName(QStringLiteral("integrationAssistantSend"));
  integrationAssistantSend_->setProperty("role", QStringLiteral("primary"));
  integrationAssistantSend_->setCursor(Qt::PointingHandCursor);
  assistantInputRow->addWidget(integrationAssistantInput_, 1);
  assistantInputRow->addWidget(integrationAssistantSend_);
  assistantLayout->addLayout(assistantInputRow);
  connect(integrationAssistantInput_, &QLineEdit::returnPressed, this,
          [this] { sendIntegrationAssistantMessage(); });
  connect(integrationAssistantSend_, &QPushButton::clicked, this,
          [this] { sendIntegrationAssistantMessage(); });
  connect(integrationAssistantQuickDebug_, &QPushButton::clicked, this, [this] {
    if (integrationAssistantInput_) {
      integrationAssistantInput_->setText(QStringLiteral("Check my bot connections and debug anything that is broken."));
      integrationAssistantInput_->setFocus();
    }
  });
  connect(integrationAssistantQuickSetup_, &QPushButton::clicked, this, [this] {
    if (integrationAssistantInput_) {
      const QString platform = integrationAssistantContextPlatform_.isEmpty()
          ? QStringLiteral("Telegram") : integrationPlatformTitle(integrationAssistantContextPlatform_);
      integrationAssistantInput_->setText(QStringLiteral("Help me set up a %1 bot connection.").arg(platform));
      integrationAssistantInput_->setFocus();
    }
  });
  connect(integrationAssistantOpenChat_, &QPushButton::clicked, this, [this] {
    const QString provider = integrationAssistantModelCombo_
        ? integrationAssistantModelCombo_->currentData(Qt::UserRole).toString() : QString();
    const QString model = integrationAssistantModelCombo_
        ? integrationAssistantModelCombo_->currentData(Qt::UserRole + 1).toString() : QString();
    QString prompt = integrationAssistantInput_ ? integrationAssistantInput_->text().trimmed() : QString();
    if (prompt.isEmpty()) prompt = QStringLiteral("Help me debug and fix my integration connections.");
    emit openIntegrationChatRequested(
        integrationAssistantContextPrompt(prompt, integrationBots_, integrationAssistantContextPlatform_,
                                          service_ && service_->isConnected()),
        provider, model);
  });

  auto makeTool = [](const QString &name, const QString &description,
                     const QJsonObject &properties, const QStringList &required) {
    ToolSchema tool;
    tool.name = name;
    tool.description = description;
    QJsonObject parameters{{QStringLiteral("type"), QStringLiteral("object")},
                           {QStringLiteral("properties"), properties}};
    if (!required.isEmpty()) parameters[QStringLiteral("required")] = QJsonArray::fromStringList(required);
    tool.parameters = parameters;
    return tool;
  };
  const QJsonObject platformProp{{QStringLiteral("type"), QStringLiteral("string")},
                                 {QStringLiteral("enum"),
                                  QJsonArray{QStringLiteral("telegram"), QStringLiteral("slack"),
                                             QStringLiteral("discord"), QStringLiteral("arattai")}},
                                 {QStringLiteral("description"), QStringLiteral("Messaging app platform.")}};
  integrationAssistantTools_ = {
      makeTool(QStringLiteral("list_integrations"),
               QStringLiteral("List every configured bot with its status, channels, chats and errors."),
               QJsonObject(), {}),
      makeTool(QStringLiteral("verify_and_connect_bot"),
               QStringLiteral("Verify credentials for a bot, send a starter message, save it and start it. "
                              "For Telegram this returns a pairing code when a chat is not paired yet."),
               QJsonObject{
                   {QStringLiteral("platform"), platformProp},
                   {QStringLiteral("name"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                   {QStringLiteral("token"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                                         {QStringLiteral("description"), QStringLiteral("Bot token or Arattai access token.")}}},
                   {QStringLiteral("channels"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                                            {QStringLiteral("description"), QStringLiteral("Comma-separated channel IDs.")}}},
                   {QStringLiteral("client_id"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                   {QStringLiteral("client_secret"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                   {QStringLiteral("starter_message"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                   {QStringLiteral("id"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                                      {QStringLiteral("description"), QStringLiteral("Existing bot id when editing.")}}}},
               {QStringLiteral("platform")}),
      makeTool(QStringLiteral("check_verification"),
               QStringLiteral("Check a pending verification (especially Telegram pairing) and return its current state."),
               QJsonObject{{QStringLiteral("verification_id"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}},
               {QStringLiteral("verification_id")}),
      makeTool(QStringLiteral("test_bot"),
               QStringLiteral("Queue a test message for an existing bot."),
               QJsonObject{{QStringLiteral("id"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}},
               {QStringLiteral("id")}),
      makeTool(QStringLiteral("toggle_bot"),
               QStringLiteral("Enable or pause an existing bot."),
               QJsonObject{{QStringLiteral("id"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                           {QStringLiteral("enabled"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}}},
               {QStringLiteral("id"), QStringLiteral("enabled")}),
      makeTool(QStringLiteral("delete_bot"),
               QStringLiteral("Remove a bot and its stored credentials."),
               QJsonObject{{QStringLiteral("id"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}},
               {QStringLiteral("id")}),
      makeTool(QStringLiteral("open_setup_wizard"),
               QStringLiteral("Open the guided setup wizard for a platform in the Integrations UI."),
               QJsonObject{{QStringLiteral("platform"), platformProp}},
               {QStringLiteral("platform")}),
  };
  integrationAssistantClient_ = new ChatClient(this);
  connect(integrationAssistantClient_, &ChatClient::textDelta, this,
          [this](const QString &requestId, const QString &delta) {
    if (requestId != integrationAssistantRequestId_ || delta.isEmpty()) return;
    if (!integrationAssistantStreamOpened_) {
      integrationAssistantStreamOpened_ = true;
      appendIntegrationAssistant(QStringLiteral("Assistant: ") + delta);
    } else if (integrationAssistantTranscript_) {
      QTextCursor cursor(integrationAssistantTranscript_->document());
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(delta);
      integrationAssistantTranscript_->verticalScrollBar()->setValue(
          integrationAssistantTranscript_->verticalScrollBar()->maximum());
    }
    integrationAssistantStreamText_ += delta;
  });
  connect(integrationAssistantClient_, &ChatClient::toolCallReady, this,
          [this](const QString &requestId, const ChatToolCall &call) {
    if (requestId != integrationAssistantRequestId_) return;
    integrationAssistantPendingCalls_.append(call);
  });
  connect(integrationAssistantClient_, &ChatClient::finished, this,
          [this](const QString &requestId, const QString &) {
    if (requestId != integrationAssistantRequestId_) return;
    if (!integrationAssistantPendingCalls_.isEmpty()) {
      ChatTurnMessage assistant;
      assistant.role = QStringLiteral("assistant");
      assistant.content = integrationAssistantStreamText_;
      assistant.toolCalls = integrationAssistantPendingCalls_;
      integrationAssistantMessages_.append(assistant);
      for (const ChatToolCall &call : integrationAssistantPendingCalls_)
        integrationAssistantToolQueue_.enqueue(call);
      integrationAssistantPendingCalls_.clear();
      integrationAssistantStreamText_.clear();
      integrationAssistantStreamOpened_ = false;
      integrationAssistantToolRunning_ = false;
      executeNextIntegrationAssistantTool();
      return;
    }
    if (integrationAssistantStreamText_.trimmed().isEmpty())
      appendIntegrationAssistant(QStringLiteral("Assistant: (No response)"));
    ChatTurnMessage assistant;
    assistant.role = QStringLiteral("assistant");
    assistant.content = integrationAssistantStreamText_.trimmed().isEmpty()
        ? QStringLiteral("(No response)") : integrationAssistantStreamText_;
    integrationAssistantMessages_.append(assistant);
    integrationAssistantStreamText_.clear();
    integrationAssistantStreamOpened_ = false;
    integrationAssistantBusy_ = false;
    integrationAssistantStatus_->clear();
    if (integrationAssistantInput_) integrationAssistantInput_->setEnabled(true);
    if (integrationAssistantSend_) integrationAssistantSend_->setEnabled(true);
    if (integrationAssistantModelCombo_) integrationAssistantModelCombo_->setEnabled(true);
    if (integrationAssistantInput_) integrationAssistantInput_->setFocus();
  });
  connect(integrationAssistantClient_, &ChatClient::failed, this,
          [this](const QString &requestId, const QString &message, bool aborted) {
    if (requestId != integrationAssistantRequestId_) return;
    if (!aborted) appendIntegrationAssistant(QStringLiteral("Assistant: Error — ") + message);
    integrationAssistantBusy_ = false;
    integrationAssistantStreamText_.clear();
    integrationAssistantStreamOpened_ = false;
    integrationAssistantPendingCalls_.clear();
    integrationAssistantToolQueue_.clear();
    integrationAssistantStatus_->clear();
    if (integrationAssistantInput_) integrationAssistantInput_->setEnabled(true);
    if (integrationAssistantSend_) integrationAssistantSend_->setEnabled(true);
    if (integrationAssistantModelCombo_) integrationAssistantModelCombo_->setEnabled(true);
  });
  integrationsStack_->addWidget(integrationsAssistantPage_);

  integrationVerifyPollTimer_ = new QTimer(this);
  integrationVerifyPollTimer_->setInterval(250);
  connect(integrationVerifyPollTimer_, &QTimer::timeout, this,
          [this] { pollIntegrationVerification(); });

  for (QLineEdit *edit : {integrationWizardNameEdit_, integrationWizardTokenEdit_,
                          integrationWizardChannelsEdit_, integrationWizardClientIdEdit_,
                          integrationWizardClientSecretEdit_, integrationWizardStarterEdit_,
                          integrationAssistantInput_}) {
    if (edit) edit->setProperty("ignoreDirty", true);
  }
  for (QLineEdit *edit : {integrationWizardNameEdit_, integrationWizardTokenEdit_,
                          integrationWizardChannelsEdit_, integrationWizardClientIdEdit_,
                          integrationWizardClientSecretEdit_}) {
    if (edit) {
      connect(edit, &QLineEdit::textChanged, this, [this] {
        if (integrationWizardError_) integrationWizardError_->hide();
      });
    }
  }
  refreshIntegrationAssistantModels();
  integrationsStack_->setCurrentWidget(integrationsLauncherPage_);
  QTimer::singleShot(0, this, [this] { refreshIntegrationsStatus(); });
  return page;
}

void SettingsDialog::refreshIntegrationsStatus()
{
  if (!integrationsServiceStatus_) return;
  const bool connected = service_ && service_->isConnected();
  if (!connected) {
    integrationsServiceStatus_->setText(QStringLiteral(
        "Background service offline — start it from the Service pill in the title bar to use bots."));
    integrationBots_ = QJsonArray();
    rebuildIntegrationBots(integrationBots_);
    return;
  }
  integrationsServiceStatus_->setText(QStringLiteral(
      "Background service connected — bots keep working when LazyCode is closed."));
  service_->request(QStringLiteral("integration_bots_list"), {},
                    [this](bool ok, const QJsonObject &reply) {
                      if (!ok || !reply.value(QStringLiteral("ok")).toBool()) return;
                      const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
                      rebuildIntegrationBots(result.value(QStringLiteral("bots")).toArray());
                    });
}

void SettingsDialog::rebuildIntegrationBots(const QJsonArray &bots)
{
  integrationBots_ = bots;
  rebuildIntegrationsLauncher();
  if (integrationsStack_ && integrationsStack_->currentWidget() == integrationsAppPage_)
    rebuildIntegrationBotsList();
}

void SettingsDialog::rebuildIntegrationsLauncher()
{
  QHash<QString, int> totals;
  QHash<QString, int> connected;
  for (const QJsonValue &value : integrationBots_) {
    const QJsonObject bot = value.toObject();
    const QString platform = bot.value(QStringLiteral("platform")).toString();
    totals[platform] += 1;
    if (bot.value(QStringLiteral("connected")).toBool(false)) connected[platform] += 1;
  }
  int totalBots = 0;
  int totalConnected = 0;
  int appsConnected = 0;
  for (const QString &platform : {QStringLiteral("telegram"), QStringLiteral("slack"),
                                  QStringLiteral("discord"), QStringLiteral("arattai")}) {
    const int count = totals.value(platform, 0);
    const int up = connected.value(platform, 0);
    totalBots += count;
    totalConnected += up;
    if (up > 0) ++appsConnected;
    IntegrationAppCard *card = integrationAppCards_.value(platform);
    if (!card) continue;
    QString status;
    if (count == 0) status = QStringLiteral("Not connected");
    else if (up > 0)
      status = QStringLiteral("%1 bot%2 · %3 connected").arg(count)
                   .arg(count == 1 ? QString() : QStringLiteral("s")).arg(up);
    else
      status = QStringLiteral("%1 bot%2 · needs attention").arg(count)
                   .arg(count == 1 ? QString() : QStringLiteral("s"));
    card->setState(count, up, status);
  }
  if (integrationsSummaryLabel_) {
    if (totalBots == 0) {
      integrationsSummaryLabel_->setText(QStringLiteral(
          "Choose an app to connect your first bot. You can add as many bots as you like to each app."));
    } else {
      integrationsSummaryLabel_->setText(QStringLiteral(
          "%1 bot%2 configured · %3 connected across %4 app%5. Choose an app to manage bots or add another.")
          .arg(totalBots).arg(totalBots == 1 ? QString() : QStringLiteral("s"))
          .arg(totalConnected).arg(appsConnected).arg(appsConnected == 1 ? QString() : QStringLiteral("s")));
    }
  }
}

QJsonObject SettingsDialog::integrationBotById(const QString &id) const
{
  if (id.isEmpty()) return QJsonObject();
  for (const QJsonValue &value : integrationBots_) {
    const QJsonObject bot = value.toObject();
    if (bot.value(QStringLiteral("id")).toString() == id) return bot;
  }
  return QJsonObject();
}

void SettingsDialog::updateIntegrationAppHeader()
{
  if (!integrationAppTitle_ || !integrationAppSubtitle_) return;
  const QString platform = integrationAppPlatform_;
  integrationAppTitle_->setText(integrationPlatformTitle(platform) + QStringLiteral(" bots"));
  integrationAppSubtitle_->setText(integrationPlatformDescription(platform));
  if (integrationAppLogo_) {
    const QPixmap logo = integrationLogoPixmap(platform, 46);
    if (!logo.isNull()) integrationAppLogo_->setPixmap(logo);
    else integrationAppLogo_->clear();
  }
  if (integrationAddBotButton_)
    integrationAddBotButton_->setText(QStringLiteral("Add %1 bot").arg(integrationPlatformTitle(platform)));
}

void SettingsDialog::openIntegrationApp(const QString &platform)
{
  integrationAppPlatform_ = platform.trimmed().toLower();
  updateIntegrationAppHeader();
  rebuildIntegrationBotsList();
  if (integrationsStack_) {
    integrationsStack_->setCurrentWidget(integrationsAppPage_);
    animateIntegrationPage(integrationsAppPage_);
  }
  if (service_ && service_->isConnected()) refreshIntegrationsStatus();
  else rebuildIntegrationsLauncher();
}

void SettingsDialog::rebuildIntegrationBotsList()
{
  if (!integrationBotsLayout_) return;
  while (QLayoutItem *item = integrationBotsLayout_->takeAt(0)) {
    if (QWidget *widget = item->widget()) widget->deleteLater();
    delete item;
  }
  integrationBotsEmpty_ = nullptr;
  QVector<QJsonObject> bots;
  for (const QJsonValue &value : integrationBots_) {
    const QJsonObject bot = value.toObject();
    if (bot.value(QStringLiteral("platform")).toString() == integrationAppPlatform_)
      bots.append(bot);
  }
  if (bots.isEmpty()) {
    auto *empty = new QLabel(QStringLiteral(
        "No %1 bots yet. Click Add %1 bot to connect your first one.")
                                 .arg(integrationPlatformTitle(integrationAppPlatform_)),
                             integrationBotsHost_);
    empty->setObjectName(QStringLiteral("integrationBotsEmpty"));
    empty->setProperty("role", QStringLiteral("muted"));
    empty->setFont(uiFont(12));
    empty->setAlignment(Qt::AlignCenter);
    empty->setWordWrap(true);
    empty->setContentsMargins(0, 26, 0, 26);
    integrationBotsEmpty_ = empty;
    integrationBotsLayout_->addWidget(empty);
    integrationBotsLayout_->addStretch(1);
    return;
  }
  for (const QJsonObject &bot : bots) {
    const QString id = bot.value(QStringLiteral("id")).toString();
    const QString name = bot.value(QStringLiteral("name")).toString();
    const bool enabled = bot.value(QStringLiteral("enabled")).toBool(true);
    const QString statusText = integrationBotStatusText(bot);
    const bool connected = bot.value(QStringLiteral("connected")).toBool(false);
    auto *row = new QFrame(integrationBotsHost_);
    row->setObjectName(QStringLiteral("integrationBotRow_") + id);
    row->setProperty("botId", id);
    const Theme &t = theme();
    row->setStyleSheet(QStringLiteral("QFrame#%1{background:%2;border:1px solid %3;border-radius:10px;}")
                           .arg(row->objectName(), cssColor(t.bgContainer), cssColor(t.border)));
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(14, 10, 10, 10);
    rowLayout->setSpacing(10);
    auto *copy = new QVBoxLayout;
    copy->setContentsMargins(0, 0, 0, 0);
    copy->setSpacing(2);
    auto *nameLabel = new QLabel(name.isEmpty() ? integrationPlatformTitle(integrationAppPlatform_) : name, row);
    nameLabel->setObjectName(QStringLiteral("integrationBotName_") + id);
    nameLabel->setFont(uiFont(14, QFont::DemiBold));
    nameLabel->setTextFormat(Qt::PlainText);
    copy->addWidget(nameLabel);
    auto *statusLabel = new QLabel(statusText, row);
    statusLabel->setObjectName(QStringLiteral("integrationBotStatus_") + id);
    statusLabel->setFont(uiFont(11, QFont::DemiBold));
    statusLabel->setStyleSheet(QStringLiteral("color:%1;")
                                   .arg(cssColor(connected ? t.success
                                                           : (enabled ? t.violet : t.textMuted))));
    copy->addWidget(statusLabel);
    auto *metaLabel = new QLabel(integrationBotMetaText(bot), row);
    metaLabel->setObjectName(QStringLiteral("integrationBotMeta_") + id);
    metaLabel->setProperty("role", QStringLiteral("muted"));
    metaLabel->setFont(uiFont(11));
    metaLabel->setWordWrap(true);
    metaLabel->setTextFormat(Qt::PlainText);
    copy->addWidget(metaLabel);
    rowLayout->addLayout(copy, 1);
    auto *toggle = new QPushButton(enabled ? QStringLiteral("Enabled") : QStringLiteral("Paused"), row);
    toggle->setObjectName(QStringLiteral("integrationBotToggle_") + id);
    toggle->setCheckable(true);
    toggle->setChecked(enabled);
    toggle->setCursor(Qt::PointingHandCursor);
    toggle->setToolTip(QStringLiteral("Enable or pause this bot"));
    connect(toggle, &QPushButton::clicked, this, [this, id, toggle](bool checked) {
      if (!service_ || !service_->isConnected()) {
        toggle->setChecked(!checked);
        emit toastRequested(QStringLiteral("The background service is offline — start it from the Service pill in the title bar."), true);
        return;
      }
      service_->request(QStringLiteral("integration_bot_toggle"),
                        QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("enabled"), checked}},
                        [this, id, toggle, checked](bool ok, const QJsonObject &reply) {
                          if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
                            toggle->setChecked(!toggle->isChecked());
                            emit toastRequested(reply.value(QStringLiteral("error")).toString(
                                                    QStringLiteral("Could not update the bot")), true);
                            return;
                          }
                          const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
                          rebuildIntegrationBots(result.value(QStringLiteral("bots")).toArray());
                          emit toastRequested(checked ? QStringLiteral("Bot enabled") : QStringLiteral("Bot paused"), false);
                        });
    });
    rowLayout->addWidget(toggle);
    auto *test = new QPushButton(QStringLiteral("Send test"), row);
    test->setObjectName(QStringLiteral("integrationBotTest_") + id);
    test->setCursor(Qt::PointingHandCursor);
    connect(test, &QPushButton::clicked, this, [this, id] {
      if (!service_ || !service_->isConnected()) {
        emit toastRequested(QStringLiteral("The background service is offline — start it from the Service pill in the title bar."), true);
        return;
      }
      service_->request(QStringLiteral("integration_bot_test"), QJsonObject{{QStringLiteral("id"), id}},
                        [this, id](bool ok, const QJsonObject &reply) {
                          if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
                            emit toastRequested(reply.value(QStringLiteral("error")).toString(
                                                    QStringLiteral("Test message failed")), true);
                            return;
                          }
                          emit toastRequested(QStringLiteral("Test message queued — check the chat."), false);
                          QTimer::singleShot(1200, this, [this] { refreshIntegrationsStatus(); });
                          Q_UNUSED(id);
                        });
    });
    rowLayout->addWidget(test);
    auto *edit = new QPushButton(QStringLiteral("Edit"), row);
    edit->setObjectName(QStringLiteral("integrationBotEdit_") + id);
    edit->setCursor(Qt::PointingHandCursor);
    connect(edit, &QPushButton::clicked, this, [this, id] {
      openIntegrationWizard(integrationAppPlatform_, id);
    });
    rowLayout->addWidget(edit);
    auto *remove = new QPushButton(QStringLiteral("Delete"), row);
    remove->setObjectName(QStringLiteral("integrationBotDelete_") + id);
    remove->setProperty("role", QStringLiteral("danger"));
    remove->setCursor(Qt::PointingHandCursor);
    connect(remove, &QPushButton::clicked, this, [this, id] {
      if (!service_ || !service_->isConnected()) {
        emit toastRequested(QStringLiteral("The background service is offline — start it from the Service pill in the title bar."), true);
        return;
      }
      service_->request(QStringLiteral("integration_bot_delete"), QJsonObject{{QStringLiteral("id"), id}},
                        [this](bool ok, const QJsonObject &reply) {
                          if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
                            emit toastRequested(reply.value(QStringLiteral("error")).toString(
                                                    QStringLiteral("Could not delete the bot")), true);
                            return;
                          }
                          const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
                          rebuildIntegrationBots(result.value(QStringLiteral("bots")).toArray());
                          emit toastRequested(QStringLiteral("Bot deleted"), false);
                        });
    });
    rowLayout->addWidget(remove);
    integrationBotsLayout_->addWidget(row);
  }
  integrationBotsLayout_->addStretch(1);
}

void SettingsDialog::updateIntegrationWizardPlatformFields()
{
  const QString platform = integrationWizardPlatform_;
  const bool editing = !integrationWizardEditId_.isEmpty();
  const QString title = integrationPlatformTitle(platform);
  if (integrationWizardTokenRow_) integrationWizardTokenRow_->setVisible(true);
  if (integrationWizardChannelsRow_) integrationWizardChannelsRow_->setVisible(platform != QStringLiteral("telegram"));
  if (integrationWizardClientIdRow_) integrationWizardClientIdRow_->setVisible(platform == QStringLiteral("arattai"));
  if (integrationWizardClientSecretRow_) integrationWizardClientSecretRow_->setVisible(platform == QStringLiteral("arattai"));
  if (integrationWizardTokenTitle_) {
    integrationWizardTokenTitle_->setText(platform == QStringLiteral("arattai")
                                              ? QStringLiteral("Access token (optional)")
                                              : QStringLiteral("Bot token"));
  }
  if (integrationWizardTokenHint_) {
    QString hint;
    if (platform == QStringLiteral("telegram"))
      hint = QStringLiteral("From @BotFather — stored in the app keychain.");
    else if (platform == QStringLiteral("slack"))
      hint = QStringLiteral("xoxb-… bot token with chat:write, channels:read and channels:history.");
    else if (platform == QStringLiteral("discord"))
      hint = QStringLiteral("Bot token from the Discord developer portal. Enable Message Content Intent.");
    else
      hint = QStringLiteral("Optional if you provide client ID and secret. Stored in the app keychain.");
    integrationWizardTokenHint_->setText(hint);
  }
  if (integrationWizardTokenEdit_) {
    QString placeholder;
    if (editing) placeholder = QStringLiteral("Leave blank to keep saved token");
    else if (platform == QStringLiteral("telegram")) placeholder = QStringLiteral("123456789:AA…");
    else if (platform == QStringLiteral("slack")) placeholder = QStringLiteral("xoxb-…");
    else if (platform == QStringLiteral("discord")) placeholder = QStringLiteral("Discord bot token");
    else placeholder = QStringLiteral("Arattai access token (optional)");
    integrationWizardTokenEdit_->setPlaceholderText(placeholder);
  }
  if (integrationWizardChannelsTitle_) {
    integrationWizardChannelsTitle_->setText(platform == QStringLiteral("arattai")
                                                  ? QStringLiteral("Channel IDs or usernames")
                                                  : QStringLiteral("Channel IDs"));
  }
  if (integrationWizardChannelsHint_) {
    if (platform == QStringLiteral("slack"))
      integrationWizardChannelsHint_->setText(QStringLiteral("Comma-separated channel IDs. Messages are polled with conversations.history."));
    else if (platform == QStringLiteral("discord"))
      integrationWizardChannelsHint_->setText(QStringLiteral("Comma-separated channel IDs where the bot may read and reply."));
    else
      integrationWizardChannelsHint_->setText(QStringLiteral("Comma-separated channel identifiers to broadcast to."));
  }
  if (integrationWizardChannelsEdit_) {
    if (platform == QStringLiteral("slack")) integrationWizardChannelsEdit_->setPlaceholderText(QStringLiteral("C01234567, C089ABC123"));
    else if (platform == QStringLiteral("discord")) integrationWizardChannelsEdit_->setPlaceholderText(QStringLiteral("123456789012345678, 987654321098765432"));
    else integrationWizardChannelsEdit_->setPlaceholderText(QStringLiteral("CT_12091PUB, design_discussions"));
  }
  if (integrationWizardClientIdEdit_) {
    integrationWizardClientIdEdit_->setPlaceholderText(editing
        ? QStringLiteral("Leave blank to keep saved client ID")
        : QStringLiteral("1000.… (Self Client client ID)"));
  }
  if (integrationWizardClientSecretEdit_) {
    integrationWizardClientSecretEdit_->setPlaceholderText(editing
        ? QStringLiteral("Leave blank to keep saved client secret")
        : QStringLiteral("Client secret"));
  }
  if (integrationWizardNameEdit_) {
    integrationWizardNameEdit_->setPlaceholderText(QStringLiteral("e.g. %1 bot").arg(title));
  }
  if (integrationWizardStarterEdit_ && integrationWizardStarterEdit_->text().trimmed().isEmpty())
    integrationWizardStarterEdit_->setText(integrationDefaultStarter());
}

bool SettingsDialog::validateIntegrationWizardFields(QString *error) const
{
  const QString platform = integrationWizardPlatform_;
  const bool editing = !integrationWizardEditId_.isEmpty();
  const QString token = integrationWizardTokenEdit_ ? integrationWizardTokenEdit_->text().trimmed() : QString();
  const QString channels = integrationWizardChannelsEdit_ ? integrationWizardChannelsEdit_->text().trimmed() : QString();
  const QString clientId = integrationWizardClientIdEdit_ ? integrationWizardClientIdEdit_->text().trimmed() : QString();
  const QString clientSecret = integrationWizardClientSecretEdit_ ? integrationWizardClientSecretEdit_->text().trimmed() : QString();
  QString message;
  if (platform == QStringLiteral("telegram")) {
    if (token.isEmpty() && !editing) message = QStringLiteral("Enter your Telegram bot token.");
  } else if (platform == QStringLiteral("slack")) {
    if (token.isEmpty() && !editing) message = QStringLiteral("Enter your Slack bot token.");
    else if (channels.isEmpty()) message = QStringLiteral("Add at least one Slack channel ID.");
  } else if (platform == QStringLiteral("discord")) {
    if (token.isEmpty() && !editing) message = QStringLiteral("Enter your Discord bot token.");
    else if (channels.isEmpty()) message = QStringLiteral("Add at least one Discord channel ID.");
  } else if (platform == QStringLiteral("arattai")) {
    if (token.isEmpty() && !editing && (clientId.isEmpty() || clientSecret.isEmpty()))
      message = QStringLiteral("Enter an Arattai access token or client ID and secret.");
    else if (channels.isEmpty()) message = QStringLiteral("Add at least one Arattai channel ID or username.");
  }
  if (!message.isEmpty()) {
    if (error) *error = message;
    return false;
  }
  return true;
}

void SettingsDialog::openIntegrationWizard(const QString &platform, const QString &botId)
{
  integrationWizardPlatform_ = platform.trimmed().toLower();
  integrationWizardEditId_ = botId.trimmed();
  cancelIntegrationVerification();
  if (!integrationWizardSteps_) return;
  const QString title = integrationPlatformTitle(integrationWizardPlatform_);
  if (integrationWizardHeader_) {
    integrationWizardHeader_->setText(integrationWizardEditId_.isEmpty()
                                          ? QStringLiteral("Connect %1 bot").arg(title)
                                          : QStringLiteral("Edit %1 bot").arg(title));
  }
  if (integrationWizardNameEdit_) integrationWizardNameEdit_->clear();
  if (integrationWizardTokenEdit_) integrationWizardTokenEdit_->clear();
  if (integrationWizardChannelsEdit_) integrationWizardChannelsEdit_->clear();
  if (integrationWizardClientIdEdit_) integrationWizardClientIdEdit_->clear();
  if (integrationWizardClientSecretEdit_) integrationWizardClientSecretEdit_->clear();
  if (integrationWizardStarterEdit_) integrationWizardStarterEdit_->setText(integrationDefaultStarter());
  if (integrationWizardError_) {
    integrationWizardError_->clear();
    integrationWizardError_->hide();
  }
  if (integrationWizardVerifyError_) {
    integrationWizardVerifyError_->clear();
    integrationWizardVerifyError_->hide();
  }
  if (integrationWizardPairingBox_) integrationWizardPairingBox_->hide();
  if (integrationWizardSpinner_) integrationWizardSpinner_->hide();
  if (integrationWizardSummary_) integrationWizardSummary_->clear();
  if (integrationWizardVerifyStatus_) integrationWizardVerifyStatus_->setText(QStringLiteral("Ready to verify."));
  if (!integrationWizardEditId_.isEmpty()) {
    const QJsonObject bot = integrationBotById(integrationWizardEditId_);
    if (!bot.isEmpty()) {
      if (integrationWizardNameEdit_) integrationWizardNameEdit_->setText(bot.value(QStringLiteral("name")).toString());
      if (integrationWizardChannelsEdit_)
        integrationWizardChannelsEdit_->setText(integrationChannelList(bot.value(QStringLiteral("channels"))).join(QStringLiteral(", ")));
      if (integrationWizardStarterEdit_) {
        const QString starter = bot.value(QStringLiteral("starter_message")).toString();
        integrationWizardStarterEdit_->setText(starter.isEmpty() ? integrationDefaultStarter() : starter);
      }
    }
  }
  updateIntegrationWizardPlatformFields();
  setIntegrationWizardStep(0, false);
  if (integrationsStack_) {
    integrationsStack_->setCurrentWidget(integrationsWizardPage_);
    animateIntegrationPage(integrationsWizardPage_);
  }
}

void SettingsDialog::updateIntegrationWizardStepButtons()
{
  if (!integrationWizardSteps_) return;
  const int step = integrationWizardSteps_->currentIndex();
  if (integrationWizardNav_) integrationWizardNav_->setVisible(step < 2);
  if (integrationWizardBackButton_) {
    integrationWizardBackButton_->setText(step == 0 ? QStringLiteral("Cancel") : QStringLiteral("Back"));
    integrationWizardBackButton_->setEnabled(true);
  }
  if (integrationWizardNextButton_) {
    if (step == 0) {
      integrationWizardNextButton_->setText(QStringLiteral("Next"));
      integrationWizardNextButton_->setEnabled(true);
    } else if (step == 1) {
      const bool busy = integrationVerifyPollTimer_ && integrationVerifyPollTimer_->isActive();
      integrationWizardNextButton_->setText(busy ? QStringLiteral("Verifying…")
                                                  : (integrationWizardVerifyError_ && integrationWizardVerifyError_->isVisible()
                                                         ? QStringLiteral("Try again") : QStringLiteral("Verify && connect")));
      integrationWizardNextButton_->setEnabled(!busy);
    }
  }
}

void SettingsDialog::setIntegrationWizardStep(int step, bool animate)
{
  if (!integrationWizardSteps_) return;
  const int target = qBound(0, step, 2);
  integrationWizardSteps_->setCurrentIndex(target);
  if (integrationWizardProgress_) integrationWizardProgress_->setStep(target);
  const QString title = integrationPlatformTitle(integrationWizardPlatform_);
  if (integrationWizardStepTitle_) {
    if (target == 0) integrationWizardStepTitle_->setText(QStringLiteral("Bot details"));
    else if (target == 1) integrationWizardStepTitle_->setText(QStringLiteral("Verify && connect"));
    else integrationWizardStepTitle_->setText(QStringLiteral("Connected"));
  }
  if (integrationWizardStepSubtitle_) {
    if (target == 0) {
      integrationWizardStepSubtitle_->setText(
          QStringLiteral("Enter the %1 bot details. You can add multiple bots to the same app.").arg(title));
    } else if (target == 1) {
      integrationWizardStepSubtitle_->setText(QStringLiteral(
          "Review the details below, then verify the credentials and send a starter message to confirm the connection."));
      const QString name = integrationWizardNameEdit_ && !integrationWizardNameEdit_->text().trimmed().isEmpty()
          ? integrationWizardNameEdit_->text().trimmed()
          : QStringLiteral("%1 bot").arg(title);
      QStringList lines;
      lines << QStringLiteral("App: %1").arg(title);
      lines << QStringLiteral("Bot name: %1").arg(name);
      if (integrationWizardPlatform_ == QStringLiteral("telegram")) {
        lines << QStringLiteral("Token: %1").arg(integrationWizardEditId_.isEmpty()
                                                     ? QStringLiteral("provided")
                                                     : QStringLiteral("saved token (leave blank to keep)"));
      } else {
        lines << QStringLiteral("Channels: %1").arg(integrationWizardChannelsEdit_ ? integrationWizardChannelsEdit_->text().trimmed() : QString());
        if (integrationWizardPlatform_ == QStringLiteral("arattai"))
          lines << QStringLiteral("Authentication: %1").arg(integrationWizardTokenEdit_ && !integrationWizardTokenEdit_->text().trimmed().isEmpty()
                                                                 ? QStringLiteral("access token") : QStringLiteral("client credentials"));
      }
      lines << QStringLiteral("Starter message: %1").arg(integrationWizardStarterEdit_ ? integrationWizardStarterEdit_->text().trimmed() : integrationDefaultStarter());
      if (integrationWizardSummary_) integrationWizardSummary_->setText(lines.join(QLatin1Char('\n')));
      if (integrationWizardVerifyError_) integrationWizardVerifyError_->hide();
      if (integrationWizardPairingBox_) integrationWizardPairingBox_->hide();
      if (integrationWizardSpinner_) integrationWizardSpinner_->hide();
      if (integrationWizardVerifyStatus_) integrationWizardVerifyStatus_->setText(QStringLiteral("Ready to verify."));
    } else {
      integrationWizardStepSubtitle_->setText(QStringLiteral(
          "The credentials were verified and the starter message was delivered."));
    }
  }
  updateIntegrationWizardStepButtons();
  if (animate) {
    if (QWidget *current = integrationWizardSteps_->currentWidget())
      animateIntegrationPage(current);
  }
  if (target == 2 && integrationSuccessTick_) integrationSuccessTick_->play();
}

void SettingsDialog::animateIntegrationPage(QWidget *page)
{
  if (!page) return;
  if (auto *existing = qobject_cast<QGraphicsOpacityEffect *>(page->graphicsEffect())) {
    existing->setOpacity(1.0);
  } else {
    auto *effect = new QGraphicsOpacityEffect(page);
    effect->setOpacity(0.0);
    page->setGraphicsEffect(effect);
  }
  auto *effect = qobject_cast<QGraphicsOpacityEffect *>(page->graphicsEffect());
  if (!effect) return;
  page->setProperty("animating", true);
  auto *animation = new QPropertyAnimation(effect, "opacity", page);
  animation->setDuration(230);
  animation->setStartValue(0.0);
  animation->setEndValue(1.0);
  animation->setEasingCurve(QEasingCurve::OutCubic);
  connect(animation, &QPropertyAnimation::finished, page, [page] {
    page->setProperty("animating", false);
    page->setGraphicsEffect(nullptr);
  });
  animation->start(QAbstractAnimation::DeleteWhenStopped);
}

void SettingsDialog::startIntegrationVerification()
{
  QString error;
  if (!validateIntegrationWizardFields(&error)) {
    if (integrationWizardVerifyError_) {
      integrationWizardVerifyError_->setText(error);
      integrationWizardVerifyError_->show();
    }
    return;
  }
  if (!service_ || !service_->isConnected()) {
    if (integrationWizardVerifyError_) {
      integrationWizardVerifyError_->setText(QStringLiteral(
          "The background service is offline — start it from the Service pill in the title bar."));
      integrationWizardVerifyError_->show();
    }
    if (integrationWizardSpinner_) integrationWizardSpinner_->hide();
    if (integrationWizardVerifyStatus_) integrationWizardVerifyStatus_->setText(QStringLiteral("Service offline"));
    updateIntegrationWizardStepButtons();
    return;
  }
  cancelIntegrationVerification();
  if (integrationWizardVerifyError_) {
    integrationWizardVerifyError_->clear();
    integrationWizardVerifyError_->hide();
  }
  if (integrationWizardPairingBox_) integrationWizardPairingBox_->hide();
  if (integrationWizardSpinner_) {
    integrationWizardSpinner_->show();
    integrationWizardSpinner_->start();
  }
  if (integrationWizardVerifyStatus_) integrationWizardVerifyStatus_->setText(QStringLiteral("Checking credentials…"));
  if (integrationWizardNextButton_) {
    integrationWizardNextButton_->setText(QStringLiteral("Verifying…"));
    integrationWizardNextButton_->setEnabled(false);
  }
  QJsonObject payload{{QStringLiteral("platform"), integrationWizardPlatform_}};
  if (!integrationWizardEditId_.isEmpty()) payload[QStringLiteral("id")] = integrationWizardEditId_;
  const QString name = integrationWizardNameEdit_ ? integrationWizardNameEdit_->text().trimmed() : QString();
  if (!name.isEmpty()) payload[QStringLiteral("name")] = name;
  const QString token = integrationWizardTokenEdit_ ? integrationWizardTokenEdit_->text().trimmed() : QString();
  if (!token.isEmpty()) payload[QStringLiteral("token")] = token;
  if (integrationWizardPlatform_ != QStringLiteral("telegram")) {
    payload[QStringLiteral("channels")] = integrationWizardChannelsEdit_
        ? integrationWizardChannelsEdit_->text().trimmed() : QString();
  }
  if (integrationWizardPlatform_ == QStringLiteral("arattai")) {
    const QString clientId = integrationWizardClientIdEdit_ ? integrationWizardClientIdEdit_->text().trimmed() : QString();
    const QString clientSecret = integrationWizardClientSecretEdit_ ? integrationWizardClientSecretEdit_->text().trimmed() : QString();
    if (!clientId.isEmpty()) payload[QStringLiteral("client_id")] = clientId;
    if (!clientSecret.isEmpty()) payload[QStringLiteral("client_secret")] = clientSecret;
  }
  const QString starter = integrationWizardStarterEdit_ ? integrationWizardStarterEdit_->text().trimmed() : QString();
  payload[QStringLiteral("starter_message")] = starter.isEmpty() ? integrationDefaultStarter() : starter;
  service_->request(QStringLiteral("integration_bot_verify_start"), payload,
                    [this](bool ok, const QJsonObject &reply) {
                      const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
                      if (!ok || !reply.value(QStringLiteral("ok")).toBool() || !result.value(QStringLiteral("ok")).toBool(true)) {
                        const QString message = reply.value(QStringLiteral("error")).toString(
                            result.value(QStringLiteral("error")).toString(QStringLiteral("Could not start verification.")));
                        if (integrationWizardSpinner_) integrationWizardSpinner_->hide();
                        if (integrationWizardVerifyStatus_) integrationWizardVerifyStatus_->setText(QStringLiteral("Verification failed"));
                        if (integrationWizardVerifyError_) {
                          integrationWizardVerifyError_->setText(message);
                          integrationWizardVerifyError_->show();
                        }
                        updateIntegrationWizardStepButtons();
                        return;
                      }
                      integrationVerifyId_ = result.value(QStringLiteral("verification_id")).toString();
                      const QJsonObject job = result.value(QStringLiteral("job")).toObject();
                      if (integrationWizardVerifyStatus_)
                        integrationWizardVerifyStatus_->setText(job.value(QStringLiteral("step")).toString(QStringLiteral("Verifying…")));
                      if (integrationWizardSpinner_) integrationWizardSpinner_->show();
                      if (integrationVerifyPollTimer_ && !integrationVerifyId_.isEmpty())
                        integrationVerifyPollTimer_->start();
                      updateIntegrationWizardStepButtons();
                    });
}

void SettingsDialog::pollIntegrationVerification()
{
  if (integrationVerifyId_.isEmpty() || !service_ || !service_->isConnected()) {
    if (integrationVerifyPollTimer_) integrationVerifyPollTimer_->stop();
    return;
  }
  service_->request(QStringLiteral("integration_bot_verify_status"),
                    QJsonObject{{QStringLiteral("verification_id"), integrationVerifyId_}},
                    [this](bool ok, const QJsonObject &reply) {
                      if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
                        const QString message = reply.value(QStringLiteral("error")).toString(
                            QStringLiteral("Verification failed"));
                        if (integrationVerifyPollTimer_) integrationVerifyPollTimer_->stop();
                        if (integrationWizardSpinner_) integrationWizardSpinner_->hide();
                        if (integrationWizardVerifyError_) {
                          integrationWizardVerifyError_->setText(message);
                          integrationWizardVerifyError_->show();
                        }
                        updateIntegrationWizardStepButtons();
                        return;
                      }
                      const QJsonObject job = reply.value(QStringLiteral("result")).toObject()
                                                  .value(QStringLiteral("job")).toObject();
                      const QString state = job.value(QStringLiteral("state")).toString();
                      if (integrationWizardVerifyStatus_)
                        integrationWizardVerifyStatus_->setText(job.value(QStringLiteral("step")).toString());
                      if (state == QStringLiteral("success")) {
                        finishIntegrationVerification(true, job);
                        return;
                      }
                      if (state == QStringLiteral("failed")) {
                        finishIntegrationVerification(false, job);
                        return;
                      }
                      const QString code = job.value(QStringLiteral("pairing_code")).toString();
                      if (!code.isEmpty()) {
                        if (integrationWizardPairingBox_) integrationWizardPairingBox_->show();
                        if (integrationWizardPairingCode_) integrationWizardPairingCode_->setText(code);
                        const QString username = job.value(QStringLiteral("username")).toString();
                        if (integrationWizardPairingHint_) {
                          integrationWizardPairingHint_->setText(
                              username.isEmpty()
                                  ? QStringLiteral("Open Telegram and send /pair %1 to your bot. This screen will continue automatically once paired.").arg(code)
                                  : QStringLiteral("Open Telegram, message @%1 with /pair %2, and this screen will continue automatically.").arg(username, code));
                        }
                      } else if (integrationWizardPairingBox_) {
                        integrationWizardPairingBox_->hide();
                      }
                      if (integrationWizardSpinner_) {
                        integrationWizardSpinner_->show();
                        integrationWizardSpinner_->start();
                      }
                      if (integrationWizardNextButton_) {
                        integrationWizardNextButton_->setText(state == QStringLiteral("pairing")
                                                                   ? QStringLiteral("Waiting for pairing…")
                                                                   : QStringLiteral("Verifying…"));
                        integrationWizardNextButton_->setEnabled(false);
                      }
                    });
}

void SettingsDialog::finishIntegrationVerification(bool ok, const QJsonObject &job)
{
  if (integrationVerifyPollTimer_) integrationVerifyPollTimer_->stop();
  integrationVerifyId_.clear();
  if (integrationWizardSpinner_) integrationWizardSpinner_->hide();
  if (integrationWizardPairingBox_) integrationWizardPairingBox_->hide();
  if (ok) {
    if (integrationWizardVerifyError_) integrationWizardVerifyError_->hide();
    const QJsonObject bot = job.value(QStringLiteral("bot")).toObject();
    QString name = bot.value(QStringLiteral("name")).toString();
    if (name.isEmpty() && integrationWizardNameEdit_) name = integrationWizardNameEdit_->text().trimmed();
    if (name.isEmpty()) name = integrationPlatformTitle(integrationWizardPlatform_) + QStringLiteral(" bot");
    const QString platformTitle = integrationPlatformTitle(integrationWizardPlatform_);
    if (integrationSuccessTitle_) integrationSuccessTitle_->setText(QStringLiteral("Successfully connected"));
    if (integrationSuccessSubtitle_)
      integrationSuccessSubtitle_->setText(QStringLiteral("%1 is connected to %2 and ready to receive messages.").arg(name, platformTitle));
    QString starter = job.value(QStringLiteral("starter_message")).toString();
    if (starter.isEmpty() && integrationWizardStarterEdit_) starter = integrationWizardStarterEdit_->text().trimmed();
    if (starter.isEmpty()) starter = integrationDefaultStarter();
    if (integrationSuccessStarter_) integrationSuccessStarter_->setText(QStringLiteral("“%1”").arg(starter));
    if (!bot.isEmpty()) {
      QJsonArray updated = integrationBots_;
      bool replaced = false;
      for (int i = 0; i < updated.size(); ++i) {
        if (updated.at(i).toObject().value(QStringLiteral("id")).toString()
            == bot.value(QStringLiteral("id")).toString()) {
          updated[i] = bot;
          replaced = true;
          break;
        }
      }
      if (!replaced) updated.append(bot);
      integrationBots_ = updated;
      rebuildIntegrationsLauncher();
    }
    setIntegrationWizardStep(2, true);
    if (integrationSuccessTick_) integrationSuccessTick_->play();
    if (service_ && service_->isConnected()) refreshIntegrationsStatus();
    emit toastRequested(QStringLiteral("%1 connected").arg(platformTitle), false);
  } else {
    const QString message = job.value(QStringLiteral("error")).toString(
        QStringLiteral("Connection failed. Check the details and try again."));
    if (integrationWizardVerifyError_) {
      integrationWizardVerifyError_->setText(message);
      integrationWizardVerifyError_->show();
    }
    if (integrationWizardVerifyStatus_) integrationWizardVerifyStatus_->setText(QStringLiteral("Connection failed"));
    updateIntegrationWizardStepButtons();
    emit toastRequested(message, true);
  }
}

void SettingsDialog::cancelIntegrationVerification()
{
  if (integrationVerifyPollTimer_) integrationVerifyPollTimer_->stop();
  const QString id = integrationVerifyId_;
  integrationVerifyId_.clear();
  if (!id.isEmpty() && service_ && service_->isConnected()) {
    service_->request(QStringLiteral("integration_bot_verify_cancel"),
                      QJsonObject{{QStringLiteral("verification_id"), id}});
  }
  if (integrationWizardSpinner_) integrationWizardSpinner_->hide();
  if (integrationWizardPairingBox_) integrationWizardPairingBox_->hide();
  if (integrationWizardNextButton_) {
    integrationWizardNextButton_->setEnabled(true);
    if (integrationWizardSteps_ && integrationWizardSteps_->currentIndex() == 1)
      integrationWizardNextButton_->setText(QStringLiteral("Verify && connect"));
  }
}

void SettingsDialog::refreshIntegrationAssistantModels()
{
  if (!integrationAssistantModelCombo_) return;
  const QString previousProvider = integrationAssistantModelCombo_->currentData(Qt::UserRole).toString();
  const QString previousModel = integrationAssistantModelCombo_->currentData(Qt::UserRole + 1).toString();
  integrationAssistantModelCombo_->clear();
  QSet<QString> seen;
  const auto addModel = [&](const QString &provider, const QString &model, const QString &label) {
    const QString cleaned = model.trimmed();
    if (cleaned.isEmpty() || provider.isEmpty()) return;
    const QString key = provider + QLatin1Char('|') + cleaned;
    if (seen.contains(key)) return;
    seen.insert(key);
    integrationAssistantModelCombo_->addItem(QStringLiteral("%1 · %2").arg(cleaned, label), provider);
    integrationAssistantModelCombo_->setItemData(integrationAssistantModelCombo_->count() - 1, cleaned,
                                                 Qt::UserRole + 1);
  };
  QString preferredProvider;
  QString preferredModel;
  if (modelCatalog_) {
    const ModelPickerData data = modelCatalog_->snapshot();
    for (const QString &model : data.endpointModels) addModel(QStringLiteral("endpoint"), model, QStringLiteral("endpoint"));
    for (const QString &model : data.websiteModels) addModel(QStringLiteral("endpoint"), model, QStringLiteral("LazyCode"));
    for (const QString &model : data.recentModels) addModel(QStringLiteral("endpoint"), model, QStringLiteral("recent"));
    addModel(QStringLiteral("endpoint"), data.endpointModel, QStringLiteral("endpoint"));
    for (const QString &model : data.claudeModels) addModel(QStringLiteral("claude"), model, QStringLiteral("Claude"));
    addModel(QStringLiteral("claude"), data.claudeModel, QStringLiteral("Claude"));
    for (const QString &model : data.detectedModels.value(QStringLiteral("opencode")))
      addModel(QStringLiteral("opencode"), model, QStringLiteral("OpenCode"));
    addModel(QStringLiteral("opencode"), data.opencodeModel, QStringLiteral("OpenCode"));
    for (const QString &model : data.detectedModels.value(QStringLiteral("antigravity")))
      addModel(QStringLiteral("antigravity"), model, QStringLiteral("Antigravity"));
    addModel(QStringLiteral("antigravity"), data.antigravityModel, QStringLiteral("Antigravity"));
    if (data.engineId == QStringLiteral("claude")) {
      preferredProvider = QStringLiteral("claude");
      preferredModel = data.claudeModel;
    } else if (data.engineId == QStringLiteral("opencode")) {
      preferredProvider = QStringLiteral("opencode");
      preferredModel = data.opencodeModel;
    } else if (data.engineId == QStringLiteral("antigravity")) {
      preferredProvider = QStringLiteral("antigravity");
      preferredModel = data.antigravityModel;
    } else {
      preferredProvider = QStringLiteral("endpoint");
      preferredModel = data.endpointModel;
    }
  }
  if (integrationAssistantModelCombo_->count() == 0) {
    addModel(QStringLiteral("endpoint"), draft_.model.isEmpty() ? QStringLiteral("gpt-4o-mini") : draft_.model,
             QStringLiteral("endpoint"));
    addModel(QStringLiteral("claude"), draft_.claudeModel, QStringLiteral("Claude"));
    addModel(QStringLiteral("opencode"), draft_.opencodeModel, QStringLiteral("OpenCode"));
    addModel(QStringLiteral("antigravity"), draft_.antigravityModel, QStringLiteral("Antigravity"));
  }
  if (preferredProvider.isEmpty()) {
    if (draft_.agentEngine == QStringLiteral("claude") && !draft_.claudeModel.isEmpty()) {
      preferredProvider = QStringLiteral("claude");
      preferredModel = draft_.claudeModel;
    } else if (draft_.agentEngine == QStringLiteral("opencode") && !draft_.opencodeModel.isEmpty()) {
      preferredProvider = QStringLiteral("opencode");
      preferredModel = draft_.opencodeModel;
    } else if (draft_.agentEngine == QStringLiteral("antigravity") && !draft_.antigravityModel.isEmpty()) {
      preferredProvider = QStringLiteral("antigravity");
      preferredModel = draft_.antigravityModel;
    } else {
      preferredProvider = QStringLiteral("endpoint");
      preferredModel = draft_.model;
    }
  }
  int selected = -1;
  if (!previousProvider.isEmpty()) {
    for (int i = 0; i < integrationAssistantModelCombo_->count(); ++i) {
      if (integrationAssistantModelCombo_->itemData(i, Qt::UserRole).toString() == previousProvider
          && integrationAssistantModelCombo_->itemData(i, Qt::UserRole + 1).toString() == previousModel) {
        selected = i;
        break;
      }
    }
  }
  if (selected < 0) {
    for (int i = 0; i < integrationAssistantModelCombo_->count(); ++i) {
      if (integrationAssistantModelCombo_->itemData(i, Qt::UserRole).toString() == preferredProvider
          && integrationAssistantModelCombo_->itemData(i, Qt::UserRole + 1).toString() == preferredModel) {
        selected = i;
        break;
      }
    }
  }
  if (selected < 0 && integrationAssistantModelCombo_->count() > 0) selected = 0;
  if (selected >= 0) integrationAssistantModelCombo_->setCurrentIndex(selected);
}

void SettingsDialog::openIntegrationAssistant(const QString &platform)
{
  integrationAssistantContextPlatform_ = platform.trimmed().toLower();
  refreshIntegrationAssistantModels();
  if (integrationAssistantInput_) {
    integrationAssistantInput_->clear();
    integrationAssistantInput_->setFocus();
  }
  if (integrationAssistantTranscript_ && integrationAssistantTranscript_->toPlainText().trimmed().isEmpty()) {
    appendIntegrationAssistant(QStringLiteral(
        "Assistant: Ask me to check your connections, debug an error, or set up a new bot. "
        "I can list, verify, test, pause and remove bots for you."));
  }
  if (integrationsStack_) {
    integrationsStack_->setCurrentWidget(integrationsAssistantPage_);
    animateIntegrationPage(integrationsAssistantPage_);
  }
}

void SettingsDialog::appendIntegrationAssistant(const QString &text)
{
  if (!integrationAssistantTranscript_) return;
  QTextCursor cursor(integrationAssistantTranscript_->document());
  cursor.movePosition(QTextCursor::End);
  if (!integrationAssistantTranscript_->document()->isEmpty()) cursor.insertBlock();
  cursor.insertText(text);
  integrationAssistantTranscript_->verticalScrollBar()->setValue(
      integrationAssistantTranscript_->verticalScrollBar()->maximum());
}

void SettingsDialog::configureIntegrationAssistantModel()
{
  if (!integrationAssistantClient_ || !integrationAssistantModelCombo_) return;
  const QString provider = integrationAssistantModelCombo_->currentData(Qt::UserRole).toString();
  const QString model = integrationAssistantModelCombo_->currentData(Qt::UserRole + 1).toString();
  if (provider == QStringLiteral("claude")) {
    integrationAssistantClient_->configure(QStringLiteral("https://api.anthropic.com/v1"),
                                           draft_.claudeApiKey, model, draft_.temperature, draft_.maxTokens);
    integrationAssistantClient_->setProviderHint(QStringLiteral("anthropic"));
    return;
  }
  QString key = apiKey();
  if (draft_.baseUrl.contains(QStringLiteral("chat.lazyconverter.space"))
      || draft_.baseUrl.contains(QStringLiteral("127.0.0.1:8787"))) {
    key = SecretStore::get(QStringLiteral("websiteToken"), paths::secretsFile());
  }
  integrationAssistantClient_->configure(draft_.baseUrl, key, model, draft_.temperature, draft_.maxTokens);
  integrationAssistantClient_->setProviderHint(
      draft_.baseUrl.contains(QStringLiteral("anthropic")) ? QStringLiteral("anthropic")
                                                           : QStringLiteral("openai"));
  integrationAssistantClient_->setReasoningEffort(draft_.reasoningEffort);
}

void SettingsDialog::sendIntegrationAssistantMessage()
{
  if (integrationAssistantBusy_ || !integrationAssistantInput_ || !integrationAssistantClient_
      || !integrationAssistantModelCombo_) {
    return;
  }
  const QString prompt = integrationAssistantInput_->text().trimmed();
  if (prompt.isEmpty()) return;
  const QString provider = integrationAssistantModelCombo_->currentData(Qt::UserRole).toString();
  const QString model = integrationAssistantModelCombo_->currentData(Qt::UserRole + 1).toString();
  integrationAssistantInput_->clear();
  appendIntegrationAssistant(QStringLiteral("You: ") + prompt);
  const bool cliEngine = provider == QStringLiteral("opencode")
      || provider == QStringLiteral("antigravity")
      || (provider == QStringLiteral("claude") && draft_.claudeApiKey.isEmpty()
          && !draft_.baseUrl.contains(QStringLiteral("anthropic")));
  if (cliEngine) {
    appendIntegrationAssistant(QStringLiteral("Assistant: Opening this in the main chat with %1 so the full engine and tools are available.").arg(model));
    emit openIntegrationChatRequested(
        integrationAssistantContextPrompt(prompt, integrationBots_, integrationAssistantContextPlatform_,
                                          service_ && service_->isConnected()),
        provider, model);
    return;
  }
  if (integrationAssistantMessages_.isEmpty()
      || integrationAssistantMessages_.first().role != QStringLiteral("system")) {
    ChatTurnMessage system;
    system.role = QStringLiteral("system");
    integrationAssistantMessages_.prepend(system);
  }
  QString systemPrompt = QStringLiteral(
      "You are the LazyCode Integrations setup assistant inside Settings → Integrations. "
      "You help users connect and debug messaging bots for Telegram, Slack, Discord and Arattai. "
      "Use the provided tools to list bots, verify and connect a bot (this checks credentials, sends the starter message, saves and starts the bot), check verification status, send a test message, enable or pause a bot, remove a bot, or open the guided setup wizard. "
      "Collect missing details before connecting: platform; bot name; token; channel IDs for Slack/Discord/Arattai; for Arattai either an access token or client_id plus client_secret; starter message is optional. "
      "For Telegram, verify_and_connect_bot returns a pairing code when no chat is paired yet: ask the user to send /pair CODE to the bot in Telegram, then call check_verification with the verification id. "
      "Arattai is broadcast-only. Slack, Discord and Telegram support commands. Never invent credentials or claim success without a successful tool result. Be concise and actionable.\n"
      "Background service connected: %1\nFocused app: %2\nCurrent bots JSON:\n%3")
      .arg(service_ && service_->isConnected() ? QStringLiteral("yes") : QStringLiteral("no"),
           integrationAssistantContextPlatform_.isEmpty() ? QStringLiteral("none") : integrationAssistantContextPlatform_,
           QString::fromUtf8(QJsonDocument(integrationBots_).toJson(QJsonDocument::Compact)));
  integrationAssistantMessages_[0].content = systemPrompt;
  ChatTurnMessage user;
  user.role = QStringLiteral("user");
  user.content = prompt;
  integrationAssistantMessages_.append(user);
  configureIntegrationAssistantModel();
  integrationAssistantStreamText_.clear();
  integrationAssistantStreamOpened_ = false;
  integrationAssistantPendingCalls_.clear();
  integrationAssistantToolQueue_.clear();
  integrationAssistantToolRunning_ = false;
  integrationAssistantBusy_ = true;
  integrationAssistantInput_->setEnabled(false);
  integrationAssistantSend_->setEnabled(false);
  integrationAssistantModelCombo_->setEnabled(false);
  if (integrationAssistantStatus_)
    integrationAssistantStatus_->setText(QStringLiteral("Thinking with %1…").arg(model));
  integrationAssistantRequestId_ = QStringLiteral("integration-assistant-")
      + QString::number(QDateTime::currentMSecsSinceEpoch());
  integrationAssistantClient_->start(integrationAssistantRequestId_, integrationAssistantMessages_,
                                     integrationAssistantTools_);
}

void SettingsDialog::executeNextIntegrationAssistantTool()
{
  if (!integrationAssistantClient_) return;
  if (integrationAssistantToolQueue_.isEmpty()) {
    integrationAssistantStreamText_.clear();
    integrationAssistantStreamOpened_ = false;
    integrationAssistantPendingCalls_.clear();
    integrationAssistantRequestId_ = QStringLiteral("integration-assistant-")
        + QString::number(QDateTime::currentMSecsSinceEpoch());
    const QString model = integrationAssistantModelCombo_
        ? integrationAssistantModelCombo_->currentData(Qt::UserRole + 1).toString() : QString();
    if (integrationAssistantStatus_)
      integrationAssistantStatus_->setText(QStringLiteral("Thinking with %1…").arg(model));
    integrationAssistantClient_->start(integrationAssistantRequestId_, integrationAssistantMessages_,
                                       integrationAssistantTools_);
    return;
  }
  const ChatToolCall call = integrationAssistantToolQueue_.dequeue();
  appendIntegrationAssistant(QStringLiteral("Assistant is running %1…").arg(call.name));
  executeIntegrationAssistantTool(call);
}

void SettingsDialog::executeIntegrationAssistantTool(const ChatToolCall &call)
{
  const auto finish = [this, call](const QJsonObject &result) {
    ChatTurnMessage toolMessage;
    toolMessage.role = QStringLiteral("tool");
    toolMessage.toolCallId = call.id;
    toolMessage.content = QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact));
    integrationAssistantMessages_.append(toolMessage);
    executeNextIntegrationAssistantTool();
  };
  const auto offline = [this, finish]() {
    if (!service_ || !service_->isConnected()) {
      finish(QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Background service is offline")}});
      return true;
    }
    return false;
  };
  if (call.name == QStringLiteral("list_integrations")) {
    if (offline()) return;
    service_->request(QStringLiteral("integration_bots_list"), {},
                      [finish](bool ok, const QJsonObject &reply) {
                        if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
                          finish(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              reply.value(QStringLiteral("error")).toString(
                                                  QStringLiteral("Could not list integrations"))}});
                          return;
                        }
                        const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
                        finish(QJsonObject{{QStringLiteral("ok"), true},
                                           {QStringLiteral("bots"), result.value(QStringLiteral("bots"))}});
                      });
    return;
  }
  if (call.name == QStringLiteral("verify_and_connect_bot")) {
    if (offline()) return;
    const QJsonObject args = call.arguments;
    QJsonObject payload;
    payload[QStringLiteral("platform")] = args.value(QStringLiteral("platform")).toString().trimmed().toLower();
    for (const QString &key : {QStringLiteral("id"), QStringLiteral("name"), QStringLiteral("token"),
                               QStringLiteral("channels"), QStringLiteral("client_id"),
                               QStringLiteral("client_secret"), QStringLiteral("starter_message")}) {
      const QJsonValue value = args.value(key);
      if (!value.isUndefined() && !value.isNull()) payload[key] = value;
    }
    service_->request(QStringLiteral("integration_bot_verify_start"), payload,
                      [this, finish](bool ok, const QJsonObject &reply) {
                        const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
                        if (!ok || !reply.value(QStringLiteral("ok")).toBool() || !result.value(QStringLiteral("ok")).toBool(true)) {
                          finish(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              reply.value(QStringLiteral("error")).toString(
                                                  result.value(QStringLiteral("error")).toString(
                                                      QStringLiteral("Could not start verification")))}});
                          return;
                        }
                        const QString verificationId = result.value(QStringLiteral("verification_id")).toString();
                        if (verificationId.isEmpty()) {
                          finish(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"), QStringLiteral("No verification id returned")}});
                          return;
                        }
                        pollIntegrationVerificationForAssistant(
                            verificationId, 0, [this, finish](const QJsonObject &job) {
                              const QString state = job.value(QStringLiteral("state")).toString();
                              QJsonObject out{{QStringLiteral("ok"), state == QStringLiteral("success")},
                                              {QStringLiteral("verification"), job}};
                              if (state == QStringLiteral("failed")) {
                                out[QStringLiteral("error")] = job.value(QStringLiteral("error")).toString();
                              } else if (state == QStringLiteral("pairing")) {
                                out[QStringLiteral("pairing_required")] = true;
                                out[QStringLiteral("message")] = QStringLiteral(
                                    "Pairing required: send /pair CODE to the Telegram bot, then call check_verification.");
                                out[QStringLiteral("error")] = QStringLiteral("Telegram pairing is required.");
                              }
                              if (state == QStringLiteral("success")) refreshIntegrationsStatus();
                              finish(out);
                            });
                      });
    return;
  }
  if (call.name == QStringLiteral("check_verification")) {
    if (offline()) return;
    const QString verificationId = call.arguments.value(QStringLiteral("verification_id")).toString().trimmed();
    if (verificationId.isEmpty()) {
      finish(QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("verification_id is required")}});
      return;
    }
    pollIntegrationVerificationForAssistant(verificationId, 0, [this, finish](const QJsonObject &job) {
      const QString state = job.value(QStringLiteral("state")).toString();
      QJsonObject out{{QStringLiteral("ok"), state == QStringLiteral("success")},
                      {QStringLiteral("verification"), job}};
      if (state == QStringLiteral("failed"))
        out[QStringLiteral("error")] = job.value(QStringLiteral("error")).toString();
      if (state == QStringLiteral("success")) refreshIntegrationsStatus();
      finish(out);
    });
    return;
  }
  if (call.name == QStringLiteral("test_bot")) {
    if (offline()) return;
    const QString id = call.arguments.value(QStringLiteral("id")).toString().trimmed();
    service_->request(QStringLiteral("integration_bot_test"), QJsonObject{{QStringLiteral("id"), id}},
                      [finish](bool ok, const QJsonObject &reply) {
                        const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
                        if (!ok || !reply.value(QStringLiteral("ok")).toBool() || !result.value(QStringLiteral("ok")).toBool(true)) {
                          finish(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              reply.value(QStringLiteral("error")).toString(
                                                  result.value(QStringLiteral("error")).toString(
                                                      QStringLiteral("Test failed")))}});
                          return;
                        }
                        finish(QJsonObject{{QStringLiteral("ok"), true},
                                           {QStringLiteral("message"), QStringLiteral("Test message queued.")},
                                           {QStringLiteral("bot"), result.value(QStringLiteral("bot"))}});
                      });
    return;
  }
  if (call.name == QStringLiteral("toggle_bot")) {
    if (offline()) return;
    const QJsonObject args = call.arguments;
    service_->request(QStringLiteral("integration_bot_toggle"),
                      QJsonObject{{QStringLiteral("id"), args.value(QStringLiteral("id")).toString().trimmed()},
                                  {QStringLiteral("enabled"), args.value(QStringLiteral("enabled")).toBool(true)}},
                      [this, finish](bool ok, const QJsonObject &reply) {
                        const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
                        if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
                          finish(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              reply.value(QStringLiteral("error")).toString(
                                                  QStringLiteral("Could not update bot"))}});
                          return;
                        }
                        refreshIntegrationsStatus();
                        finish(QJsonObject{{QStringLiteral("ok"), true},
                                           {QStringLiteral("bot"), result.value(QStringLiteral("bot"))}});
                      });
    return;
  }
  if (call.name == QStringLiteral("delete_bot")) {
    if (offline()) return;
    const QString id = call.arguments.value(QStringLiteral("id")).toString().trimmed();
    service_->request(QStringLiteral("integration_bot_delete"), QJsonObject{{QStringLiteral("id"), id}},
                      [this, finish](bool ok, const QJsonObject &reply) {
                        const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
                        if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
                          finish(QJsonObject{{QStringLiteral("ok"), false},
                                             {QStringLiteral("error"),
                                              reply.value(QStringLiteral("error")).toString(
                                                  QStringLiteral("Could not delete bot"))}});
                          return;
                        }
                        refreshIntegrationsStatus();
                        finish(QJsonObject{{QStringLiteral("ok"), true},
                                           {QStringLiteral("message"), QStringLiteral("Bot deleted.")},
                                           {QStringLiteral("bots"), result.value(QStringLiteral("bots"))}});
                      });
    return;
  }
  if (call.name == QStringLiteral("open_setup_wizard")) {
    const QString platform = call.arguments.value(QStringLiteral("platform")).toString().trimmed().toLower();
    if (platform.isEmpty()) {
      finish(QJsonObject{{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("platform is required")}});
      return;
    }
    openIntegrationWizard(platform);
    finish(QJsonObject{{QStringLiteral("ok"), true},
                       {QStringLiteral("message"), QStringLiteral("Opened the setup wizard for %1.").arg(platform)}});
    return;
  }
  finish(QJsonObject{{QStringLiteral("ok"), false},
                     {QStringLiteral("error"), QStringLiteral("Unknown tool: %1").arg(call.name)}});
}

void SettingsDialog::pollIntegrationVerificationForAssistant(
    const QString &verificationId, int attempt, std::function<void(const QJsonObject &)> done)
{
  if (!service_ || !service_->isConnected()) {
    if (done) done(QJsonObject{{QStringLiteral("id"), verificationId},
                               {QStringLiteral("state"), QStringLiteral("failed")},
                               {QStringLiteral("error"), QStringLiteral("Background service is offline")}});
    return;
  }
  if (attempt > 60) {
    if (done) done(QJsonObject{{QStringLiteral("id"), verificationId},
                               {QStringLiteral("state"), QStringLiteral("failed")},
                               {QStringLiteral("error"), QStringLiteral("Verification timed out")}});
    return;
  }
  service_->request(QStringLiteral("integration_bot_verify_status"),
                    QJsonObject{{QStringLiteral("verification_id"), verificationId}},
                    [this, verificationId, attempt, done](bool ok, const QJsonObject &reply) {
                      if (!ok || !reply.value(QStringLiteral("ok")).toBool()) {
                        if (done) done(QJsonObject{{QStringLiteral("id"), verificationId},
                                                   {QStringLiteral("state"), QStringLiteral("failed")},
                                                   {QStringLiteral("error"),
                                                    reply.value(QStringLiteral("error")).toString(
                                                        QStringLiteral("Verification failed"))}});
                        return;
                      }
                      const QJsonObject job = reply.value(QStringLiteral("result")).toObject()
                                                  .value(QStringLiteral("job")).toObject();
                      const QString state = job.value(QStringLiteral("state")).toString();
                      if (state == QStringLiteral("running")) {
                        QTimer::singleShot(300, this, [this, verificationId, attempt, done] {
                          pollIntegrationVerificationForAssistant(verificationId, attempt + 1, done);
                        });
                        return;
                      }
                      if (state == QStringLiteral("success")) refreshIntegrationsStatus();
                      if (done) done(job);
                    });
}

QWidget *SettingsDialog::buildSecretsPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("Secrets")));
  layout->addSpacing(4);
  layout->addWidget(subtitleLabel(
      QStringLiteral("Passwords, tokens and URLs the agent may need. Values are encrypted at "
                     "rest in the app keychain and injected as environment variables into agent "
                     "processes - never written into the conversation.")));

  QVBoxLayout *stored = addSection(layout, QStringLiteral("Stored secrets"),
                                   QStringLiteral("Named values stored on this machine."));
  secretsListHost_ = new QWidget(page);
  auto *listLayout = new QVBoxLayout(secretsListHost_);
  listLayout->setContentsMargins(12, 4, 8, 8);
  listLayout->setSpacing(6);
  listLayout->addStretch(1);
  stored->addWidget(secretsListHost_);

  auto *noticeHost = new QWidget(page);
  auto *noticeHostLayout = new QHBoxLayout(noticeHost);
  noticeHostLayout->setContentsMargins(12, 4, 8, 8);
  noticeHostLayout->setSpacing(8);
  auto *noticeIcon = new QLabel(noticeHost);
  noticeIcon->setPixmap(iconPixmap(QStringLiteral("alert"), 14, theme().violet,
                                   devicePixelRatioF()));
  noticeHostLayout->addWidget(noticeIcon, 0, Qt::AlignTop);
  secretsNotice_ = mutedLabel(QString());
  secretsNotice_->setParent(noticeHost);
  secretsNotice_->setFont(uiFont(11));
  noticeHostLayout->addWidget(secretsNotice_, 1);
  stored->addWidget(noticeHost);

  QVBoxLayout *addSecret = addSection(layout, QStringLiteral("Add a secret"),
                                      QStringLiteral("Reference one in a command as $NAME."));
  secretNameEdit_ = new QLineEdit(page);
  secretNameEdit_->setFont(codeFont(12));
  secretNameEdit_->setPlaceholderText(QStringLiteral("DEPLOY_URL"));
  styleField(secretNameEdit_);
  secretNameEdit_->setFont(codeFont(12));
  addSettingRow(addSecret, 6, QStringLiteral("Name"),
                QStringLiteral("Starts with a letter; A-Z, 0-9 and _ only."), secretNameEdit_);
  secretValueEdit_ = new QLineEdit(page);
  secretValueEdit_->setEchoMode(QLineEdit::Password);
  secretValueEdit_->setFont(codeFont(12));
  secretValueEdit_->setPlaceholderText(QStringLiteral("https://… or a password"));
  styleField(secretValueEdit_);
  secretValueEdit_->setFont(codeFont(12));
  addSettingRow(addSecret, 6, QStringLiteral("Value"),
                QStringLiteral("Masked after saving."), secretValueEdit_);

  auto *addButton = new QPushButton(QStringLiteral("Add secret"), page);
  addButton->setCursor(Qt::PointingHandCursor);
  addButton->setIcon(QIcon(iconPixmap(QStringLiteral("plus"), 12, theme().textSecondary,
                                      devicePixelRatioF())));
  connect(addButton, &QPushButton::clicked, this, [this] {
    QString name = secretNameEdit_->text().trimmed().toUpper();
    for (QChar &ch : name) {
      if (!((ch >= QLatin1Char('A') && ch <= QLatin1Char('Z'))
            || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) || ch == QLatin1Char('_'))) {
        ch = QLatin1Char('_');
      }
    }
    const QString value = secretValueEdit_->text();
    static const QRegularExpression valid(QStringLiteral("^[A-Z][A-Z0-9_]{0,39}$"));
    if (!valid.match(name).hasMatch()) {
      emit toastRequested(QStringLiteral("Secret names start with a letter and use A-Z, 0-9 and _"),
                          true);
      return;
    }
    if (value.isEmpty()) {
      emit toastRequested(QStringLiteral("Enter a value for the secret"), true);
      return;
    }
    secretDraft_.insert(name, value);
    secretRemoved_.remove(name);
    secretNameEdit_->clear();
    secretValueEdit_->clear();
    refreshSecretsRows();
  });
  addSettingRow(addSecret, 6, QStringLiteral("Save secret"),
                QStringLiteral("The value is write-only once stored."), addButton);

  QVBoxLayout *keychain = addSection(
      layout, QStringLiteral("App keychain"),
      QStringLiteral("Encrypt all stored secrets with a master password."));
  auto *keychainHost = new QWidget(page);
  auto *keychainLayout = new QVBoxLayout(keychainHost);
  keychainLayout->setContentsMargins(0, 0, 0, 0);
  keychainLayout->setSpacing(6);
  vaultButton_ = new QPushButton(keychainHost);
  vaultButton_->setCursor(Qt::PointingHandCursor);
  vaultButton_->setToolTip(QStringLiteral("Encrypt all stored secrets with a master password"));
  connect(vaultButton_, &QPushButton::clicked, this, [this] {
    const QString file = paths::secretsFile();
    if (!SecretStore::vaultExists(file)) {
      if (SecretStore::createVaultWithPrompt(file))
        emit toastRequested(QStringLiteral("App keychain created — secrets are now encrypted at rest"),
                            false);
    } else if (!SecretStore::vaultUnlocked(file)) {
      (void)SecretStore::load(file); // prompts to unlock via the registered callback
    } else {
      SecretStore::lockVault(file);
      emit toastRequested(QStringLiteral("App keychain locked"), false);
    }
    refreshSecretsRows();
  });
  keychainLayout->addWidget(vaultButton_, 0, Qt::AlignLeft);
  changePasswordButton_ = new QPushButton(QStringLiteral("Change master password"), keychainHost);
  changePasswordButton_->setCursor(Qt::PointingHandCursor);
  changePasswordButton_->setFlat(true);
  connect(changePasswordButton_, &QPushButton::clicked, this, [this] {
    bool ok = false;
    const QString nw = glassGetText(this, QStringLiteral("Change master password"),
                                    QStringLiteral("New master password:"),
                                    QString(), &ok, true);
    if (!ok)
      return;
    if (nw.size() < 8) {
      emit toastRequested(QStringLiteral("Password must be at least 8 characters."), true);
      return;
    }
    bool ok2 = false;
    const QString confirm = glassGetText(this, QStringLiteral("Change master password"),
                                         QStringLiteral("Confirm new master password:"),
                                         QString(), &ok2, true);
    if (!ok2 || confirm != nw) {
      emit toastRequested(QStringLiteral("Passwords do not match."), true);
      return;
    }
    if (SecretStore::changeVaultPassword(paths::secretsFile(), nw))
      emit toastRequested(QStringLiteral("Master password changed"), false);
    else
      emit toastRequested(QStringLiteral("Could not change the master password."), true);
  });
  keychainLayout->addWidget(changePasswordButton_, 0, Qt::AlignLeft);
  forgetPasswordButton_ = new QPushButton(QStringLiteral("Forgot master password?"), keychainHost);
  forgetPasswordButton_->setCursor(Qt::PointingHandCursor);
  forgetPasswordButton_->setFlat(true);
  connect(forgetPasswordButton_, &QPushButton::clicked, this, [this] {
    const QString file = paths::secretsFile();
    if (!SecretStore::vaultExists(file))
      return;
    if (!SecretStore::vaultHasWebsiteTokenReset(file)) {
      emit toastRequested(
          QStringLiteral("No website sign-in token is linked to this keychain, so it cannot be "
                         "reset that way. Unlock with your current master password and sign in "
                         "(Account tab) first — token reset will then be available here."),
          true);
      return;
    }
    QStringList tokenValues;
    if (!promptGlassFields(
            this, QStringLiteral("Reset master password"),
            QStringLiteral("Forgot your master password? Paste your LazyCode login token to "
                           "prove it's your account. Your stored secrets stay encrypted and "
                           "untouched — you'll set a new password next."),
            {QStringLiteral("Paste your LazyCode login token")},
            QStringLiteral("Verify token"), &tokenValues))
      return;
    const QString token = tokenValues.value(0).trimmed();
    QString email;
    qint64 expiresAtSec = 0;
    if (!decodeWebsiteTokenClaims(token, &email, &expiresAtSec)
        || expiresAtSec <= QDateTime::currentSecsSinceEpoch()) {
      emit toastRequested(
          QStringLiteral("That token is invalid or expired. Sign in again to get a fresh one."),
          true);
      return;
    }
    if (!email.isEmpty() && !draft_.profileEmail.trimmed().isEmpty()
        && email.compare(draft_.profileEmail.trimmed(), Qt::CaseInsensitive) != 0) {
      emit toastRequested(QStringLiteral("That token belongs to a different account."), true);
      return;
    }
    QStringList passwordValues;
    if (!promptGlassFields(
            this, QStringLiteral("Set a new master password"),
            QStringLiteral("Token verified. Choose a new master password — your stored "
                           "secrets are kept exactly as they are."),
            {QStringLiteral("New master password"), QStringLiteral("Confirm new master password")},
            QStringLiteral("Set new password"), &passwordValues))
      return;
    if (passwordValues.value(0).size() < 8) {
      emit toastRequested(QStringLiteral("Password must be at least 8 characters."), true);
      return;
    }
    if (passwordValues.value(0) != passwordValues.value(1)) {
      emit toastRequested(QStringLiteral("Passwords do not match."), true);
      return;
    }
    if (SecretStore::resetVaultPasswordWithWebsiteToken(file, token, passwordValues.value(0)))
      emit toastRequested(QStringLiteral("Master password reset — keychain unlocked"), false);
    else
      emit toastRequested(QStringLiteral("That token does not match this keychain."), true);
    refreshSecretsRows();
  });
  keychainLayout->addWidget(forgetPasswordButton_, 0, Qt::AlignLeft);
  addSettingRow(keychain, 6, QStringLiteral("Keychain"),
                QStringLiteral("Stored values live in the app keychain when one exists."),
                keychainHost);

  refreshSecretsRows();
  layout->addStretch(1);
  return page;
}

void SettingsDialog::refreshSecretsRows()
{
  if (!secretsListHost_) return;
  auto *layout = qobject_cast<QVBoxLayout *>(secretsListHost_->layout());
  if (!layout) return;
  while (layout->count() > 1) {
    QLayoutItem *item = layout->takeAt(0);
    if (QWidget *widget = item->widget()) {
      widget->hide();
      widget->deleteLater();
    }
    delete item;
  }

  QStringList names = draft_.namedSecrets.keys();
  for (const QString &name : secretDraft_.keys()) {
    if (!names.contains(name)) names.append(name);
  }
  names.sort();
  bool any = false;
  for (const QString &name : names) {
    if (secretRemoved_.contains(name)) continue;
    any = true;
    auto *row = new SecretRowBox(secretsListHost_);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(10, 7, 10, 7);
    rowLayout->setSpacing(10);
    auto *nameLabel = new QLabel(name, row);
    nameLabel->setFont(codeFont(11.5));
    nameLabel->setProperty("role", QStringLiteral("body"));
    nameLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    rowLayout->addWidget(nameLabel, 1);
    const bool unsaved = secretDraft_.contains(name);
    auto *tag = new ChipBox(theme().bgMuted, 8, row);
    auto *tagLayout = new QHBoxLayout(tag);
    tagLayout->setContentsMargins(6, 2, 6, 2);
    auto *tagLabel = new QLabel(unsaved ? QStringLiteral("UNSAVED") : QStringLiteral("STORED"), tag);
    {
      QFont tagFont = uiFont(10, QFont::DemiBold);
      tagFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.36);
      tagLabel->setFont(tagFont);
    }
    tagLabel->setProperty("role", QStringLiteral("muted"));
    tagLayout->addWidget(tagLabel);
    rowLayout->addWidget(tag);
    auto *masked = new QLabel(QStringLiteral("••••••••"), row);
    {
      QFont maskedFont = codeFont(10);
      maskedFont.setLetterSpacing(QFont::AbsoluteSpacing, 2.0);
      masked->setFont(maskedFont);
    }
    masked->setProperty("role", QStringLiteral("muted"));
    rowLayout->addWidget(masked);
    auto *remove = new QPushButton(QStringLiteral("Remove"), row);
    remove->setFlat(true);
    remove->setCursor(Qt::PointingHandCursor);
    remove->setFont(uiFont(11));
    remove->setProperty("role", QStringLiteral("danger"));
    connect(remove, &QPushButton::clicked, this, [this, name] {
      secretDraft_.remove(name);
      secretRemoved_.insert(name);
      refreshSecretsRows();
    });
    rowLayout->addWidget(remove);
    layout->insertWidget(layout->count() - 1, row);
  }
  if (!any) {
    auto *empty = mutedLabel(QStringLiteral("No secrets stored yet."));
    empty->setParent(secretsListHost_);
    empty->setContentsMargins(2, 4, 2, 4);
    layout->insertWidget(layout->count() - 1, empty);
  }

  const QString file = paths::secretsFile();
  if (secretsNotice_) {
    if (SecretStore::vaultExists(file)) {
      QString text = SecretStore::vaultUnlocked(file)
          ? QStringLiteral("Secrets are encrypted at rest in the app keychain vault.")
          : QStringLiteral("The app keychain is locked — unlock it to use stored secrets.");
      const qint64 rememberExpiry = SecretStore::rememberedUnlockExpiryMs(file);
      if (rememberExpiry > 0)
        text += QStringLiteral(" Unlocked until %1 — you'll be asked again after that "
                               "(14-day remember).")
                    .arg(QDateTime::fromMSecsSinceEpoch(rememberExpiry)
                             .toString(QStringLiteral("d MMM yyyy")));
      secretsNotice_->setText(text);
    } else {
      secretsNotice_->setText(QStringLiteral(
          "No app keychain yet — secrets are stored as individual owner-only files. "
          "Create a keychain to encrypt them with a master password."));
    }
  }
  if (vaultButton_) {
    vaultButton_->setText(!SecretStore::vaultExists(file)
                              ? QStringLiteral("Create app keychain")
                              : (SecretStore::vaultUnlocked(file)
                                     ? QStringLiteral("Lock keychain")
                                     : QStringLiteral("Unlock keychain")));
  }
  if (changePasswordButton_)
    changePasswordButton_->setVisible(SecretStore::vaultUnlocked(file));
  if (forgetPasswordButton_)
    forgetPasswordButton_->setVisible(SecretStore::vaultExists(file));
  updateDirtyState();
}

QWidget *SettingsDialog::buildAccountPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("Account")));
  layout->addSpacing(4);
  layout->addWidget(subtitleLabel(QStringLiteral("Your LazyCode account and hosted usage.")));

  QVBoxLayout *identity = addSection(layout, QStringLiteral("Identity"),
                                     QStringLiteral("Shown on tasks and shared workspaces."));
  auto *hero = new QWidget(page);
  hero->setFixedWidth(kFieldWidth);
  auto *heroLayout = new QHBoxLayout(hero);
  heroLayout->setContentsMargins(0, 0, 0, 0);
  heroLayout->setSpacing(12);
  const QString displayName = draft_.signedIn
      ? (draft_.profileName.isEmpty() ? QStringLiteral("Signed in") : draft_.profileName)
      : QStringLiteral("Not signed in");
  accountAvatar_ = new Avatar(draft_.profileName.isEmpty() ? QStringLiteral("?")
                                                          : draft_.profileName.left(1),
                              44, hero);
  heroLayout->addWidget(accountAvatar_, 0, Qt::AlignTop);
  auto *heroCopy = new QWidget(hero);
  auto *heroCopyLayout = new QVBoxLayout(heroCopy);
  heroCopyLayout->setContentsMargins(0, 0, 0, 0);
  heroCopyLayout->setSpacing(2);
  accountNameLabel_ = new QLabel(displayName, heroCopy);
  accountNameLabel_->setFont(uiFont(14, QFont::DemiBold));
  accountNameLabel_->setProperty("role", QStringLiteral("body"));
  accountNameLabel_->setTextFormat(Qt::PlainText);
  accountNameLabel_->setWordWrap(true);
  accountEmailLabel_ = new QLabel(draft_.signedIn
                                      ? (draft_.profileEmail.isEmpty()
                                             ? QStringLiteral("lazycoder account")
                                             : draft_.profileEmail)
                                      : QStringLiteral("Sign in on the website to use hosted "
                                                       "LazyCode models."),
                                  heroCopy);
  accountEmailLabel_->setFont(uiFont(11));
  accountEmailLabel_->setProperty("role", QStringLiteral("muted"));
  accountEmailLabel_->setTextFormat(Qt::PlainText);
  accountEmailLabel_->setWordWrap(true);
  heroCopyLayout->addWidget(accountNameLabel_);
  heroCopyLayout->addWidget(accountEmailLabel_);
  heroLayout->addWidget(heroCopy, 1);
  addSettingRow(identity, 7, QStringLiteral("Profile"),
                QStringLiteral("Managed by website sign-in."), hero);

  accountAuthButton_ = new QPushButton(
      draft_.signedIn ? QStringLiteral("Sign out") : QStringLiteral("Sign in with website…"), page);
  accountAuthButton_->setCursor(Qt::PointingHandCursor);
  accountAuthButton_->setProperty("role", QStringLiteral("muted"));
  connect(accountAuthButton_, &QPushButton::clicked, this, [this] {
    if (draft_.signedIn) {
      emit signOutRequested();
      return;
    }
    if (promptForWebsiteToken(this, draft_)) {
      accountNameLabel_->setText(draft_.profileName.isEmpty() ? QStringLiteral("Signed in")
                                                              : draft_.profileName);
      accountEmailLabel_->setText(draft_.profileEmail.isEmpty()
                                      ? QStringLiteral("lazycoder account")
                                      : draft_.profileEmail);
      if (accountAvatar_)
        accountAvatar_->setInitial(draft_.profileName.isEmpty() ? QStringLiteral("?")
                                                                 : draft_.profileName.left(1));
      accountAuthButton_->setText(QStringLiteral("Sign out"));
      // Reflect the new identity in the General profile labels too.
      if (profileName_)
        profileName_->setText(draft_.profileName.isEmpty() ? QStringLiteral("Signed in")
                                                           : draft_.profileName);
      if (profileEmail_)
        profileEmail_->setText(draft_.profileEmail.isEmpty() ? QStringLiteral("lazycoder account")
                                                             : draft_.profileEmail);
      emit toastRequested(QStringLiteral("Signed in"), false);
      updateDirtyState();
    }
  });
  addSettingRow(identity, 7, QStringLiteral("Website session"),
                QStringLiteral("Sign in to sync your LazyCode profile."), accountAuthButton_);

  QVBoxLayout *usage = addSection(layout, QStringLiteral("LazyCode usage"),
                                  QStringLiteral("Hosted model usage for this account."));
  const auto usageControl = [page](const QString &value) {
    auto *host = new QWidget(page);
    host->setFixedWidth(kFieldWidth);
    auto *hostLayout = new QHBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(8);
    auto *valueLabel = new QLabel(value, host);
    valueLabel->setFont(uiFont(12, QFont::DemiBold));
    valueLabel->setProperty("role", QStringLiteral("body"));
    hostLayout->addWidget(valueLabel);
    hostLayout->addStretch(1);
    auto *chip = roleLabel(QStringLiteral("Coming soon"), "accent");
    chip->setParent(host);
    chip->setFont(uiFont(10, QFont::DemiBold));
    hostLayout->addWidget(chip);
    return host;
  };
  addSettingRow(usage, 7, QStringLiteral("Tokens used"), QString(), usageControl(QStringLiteral("—")));
  addSettingRow(usage, 7, QStringLiteral("Hosted models"), QString(),
                usageControl(QStringLiteral("—")));
  addSettingRow(usage, 7, QStringLiteral("Hosted models launch"),
                QStringLiteral("Hosted LazyCode models haven't launched yet, so there is no "
                               "hosted usage to show. Usage on your own endpoint is counted in "
                               "the Usage dashboard (account menu)."),
                nullptr);

  layout->addStretch(1);
  return page;
}

QWidget *SettingsDialog::buildAboutPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("About")));
  layout->addSpacing(4);
  layout->addWidget(subtitleLabel(QStringLiteral("Version, environment and links.")));

  QVBoxLayout *about = addSection(layout, QStringLiteral("LazyCode"));
  auto *heroHost = new QWidget(page);
  auto *heroHostLayout = new QVBoxLayout(heroHost);
  heroHostLayout->setContentsMargins(12, 6, 8, 12);
  auto *hero = new QWidget(heroHost);
  auto *heroLayout = new QHBoxLayout(hero);
  heroLayout->setContentsMargins(0, 0, 0, 0);
  heroLayout->setSpacing(14);
  auto *logo = new QLabel(hero);
  logo->setPixmap(appIcon().pixmap(40, 40));
  logo->setFixedSize(40, 40);
  heroLayout->addWidget(logo, 0, Qt::AlignTop);
  auto *heroCopy = new QWidget(hero);
  auto *heroCopyLayout = new QVBoxLayout(heroCopy);
  heroCopyLayout->setContentsMargins(0, 0, 0, 0);
  heroCopyLayout->setSpacing(2);
  auto *heroTitle = new QLabel(QStringLiteral("LazyCode"), heroCopy);
  heroTitle->setFont(uiFont(15, QFont::DemiBold));
  heroTitle->setProperty("role", QStringLiteral("body"));
  auto *version = new QLabel(QStringLiteral("Version %1").arg(QStringLiteral(LAZYCODER_VERSION)),
                             heroCopy);
  version->setFont(codeFont(10));
  version->setProperty("role", QStringLiteral("muted"));
  auto *copy = mutedLabel(
      QStringLiteral("A local-first agentic coding workspace for building with AI — tasks, "
                     "agents, terminals and Docker in one native desktop app."));
  copy->setParent(heroCopy);
  copy->setFont(uiFont(11));
  heroCopyLayout->addWidget(heroTitle);
  heroCopyLayout->addWidget(version);
  heroCopyLayout->addWidget(copy);
  heroLayout->addWidget(heroCopy, 1);
  heroHostLayout->addWidget(hero);
  about->addWidget(heroHost);

  QVBoxLayout *environment = addSection(layout, QStringLiteral("Environment"));
  const auto valueLabel = [page](const QString &value, bool code) {
    auto *label = new QLabel(value, page);
    label->setFont(code ? codeFont(11) : uiFont(12));
    label->setProperty("role", QStringLiteral("body"));
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setWordWrap(true);
    label->setMaximumWidth(kFieldWidth);
    return label;
  };
  addSettingRow(environment, 8, QStringLiteral("Version"), QString(),
                valueLabel(QStringLiteral(LAZYCODER_VERSION), true));
  addSettingRow(environment, 8, QStringLiteral("Platform"), QString(),
                valueLabel(QSysInfo::prettyProductName() + QStringLiteral(" / ")
                               + QSysInfo::currentCpuArchitecture(),
                           false));
  const QString dataPath = paths::userDataDir();
  auto *dataButton = new QPushButton(page);
  dataButton->setCursor(Qt::PointingHandCursor);
  dataButton->setFont(codeFont(11));
  dataButton->setToolTip(dataPath);
  {
    const int available = kFieldWidth - 24;
    dataButton->setText(QFontMetrics(codeFont(11)).elidedText(dataPath, Qt::ElideMiddle, available));
  }
  dataButton->setFixedWidth(kFieldWidth);
  connect(dataButton, &QPushButton::clicked, this, [this, dataPath] {
    QApplication::clipboard()->setText(dataPath);
    emit toastRequested(QStringLiteral("Path copied"), false);
  });
  addSettingRow(environment, 8, QStringLiteral("Data folder"),
                QStringLiteral("Click to copy the path."), dataButton);

  QVBoxLayout *links = addSection(layout, QStringLiteral("Links"));
  const auto githubIcon = [this] {
    const int px = qMax(12, int(12 * devicePixelRatioF()));
    const QImage mark(QStringLiteral(":/resources/github.svg"));
    const QImage scaled = mark.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                              .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage tinted(scaled.size(), QImage::Format_ARGB32_Premultiplied);
    tinted.fill(theme().textSecondary);
    QPainter painter(&tinted);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    painter.drawImage(0, 0, scaled);
    painter.end();
    QPixmap pixmap = QPixmap::fromImage(tinted);
    pixmap.setDevicePixelRatio(devicePixelRatioF());
    return QIcon(pixmap);
  };
  const auto linkButton = [this, page](const QIcon &icon, const QString &label,
                                       const QString &url) {
    auto *button = new QPushButton(label, page);
    button->setCursor(Qt::PointingHandCursor);
    button->setIcon(icon);
    connect(button, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
    return button;
  };
  addSettingRow(links, 8, QStringLiteral("Website"), QString(),
                linkButton(QIcon(iconPixmap(QStringLiteral("globe"), 12, theme().textSecondary,
                                           devicePixelRatioF())),
                           QStringLiteral("lazycode.lazyconverter.space"),
                           QStringLiteral("https://lazycode.lazyconverter.space")));
  addSettingRow(links, 8, QStringLiteral("GitHub"), QString(),
                linkButton(githubIcon(), QStringLiteral("github.com/SanjaiM89"),
                           QStringLiteral("https://github.com/SanjaiM89")));
  addSettingRow(links, 8, QStringLiteral("Terms & Conditions"),
                QStringLiteral("Terms & Privacy — read them on the website."),
                linkButton(QIcon(iconPixmap(QStringLiteral("globe"), 12, theme().textSecondary,
                                            devicePixelRatioF())),
                           QStringLiteral("Terms & Conditions"),
                           QStringLiteral("https://lazycode.lazyconverter.space/terms")));
  addSettingRow(links, 8, QStringLiteral("Privacy Policy"), QString(),
                linkButton(QIcon(iconPixmap(QStringLiteral("shield"), 12, theme().textSecondary,
                                            devicePixelRatioF())),
                           QStringLiteral("Privacy Policy"),
                           QStringLiteral("https://lazycode.lazyconverter.space/privacy")));

  QVBoxLayout *reset = addSection(
      layout, QStringLiteral("Reset"),
      QStringLiteral("Restore defaults, clear the stored key and mark onboarding incomplete."));
  auto *resetButton = new QPushButton(QStringLiteral("Reset all settings"), page);
  resetButton->setCursor(Qt::PointingHandCursor);
  resetButton->setProperty("role", QStringLiteral("danger"));
  connect(resetButton, &QPushButton::clicked, this, [this] {
    if (glassConfirm(this, QStringLiteral("Reset all settings?"),
                     QStringLiteral("Restore defaults, clear the stored key and mark "
                                    "onboarding incomplete."),
                     QStringLiteral("Reset"), true)) {
      emit resetRequested();
    }
  });
  addSettingRow(reset, 8, QStringLiteral("Reset all settings"),
                QStringLiteral("This cannot be undone."), resetButton);

  layout->addStretch(1);
  return page;
}

SettingsDialog::~SettingsDialog()
{
  // Stop an in-flight generation poll; its watcher is a child and will not
  // deliver a result after destruction.
  if (generationCancel_) generationCancel_->store(true);
  // Any staged draft that was not committed by applyTo() is narrowed to this
  // dialog's lifetime (Cancel, Escape, or closing the window).
  discardBackgroundDraft();
  if (!customBackgroundCommitted_ && !pendingCustomBackground_.isEmpty())
    QFile::remove(pendingCustomBackground_);
}

void SettingsDialog::applyTo(AppSettings *settings)
{
  if (!settings) return;
  settings->signedIn = draft_.signedIn;
  if (themePicker_) settings->theme = themePicker_->current();
  else if (theme_) settings->theme = theme_->currentText();
  settings->profileName = draft_.profileName;
  settings->profileEmail = draft_.profileEmail;
  settings->profilePhotoUrl = draft_.profilePhotoUrl;
  if (density_) settings->uiDensity = density_->currentData().toString();
  if (timelineDetail_) settings->timelineDetail = timelineDetail_->currentData().toString();
  if (language_) settings->language = language_->currentData().toString();
  if (fontSize_) settings->fontSize = fontSize_->value();
  if (uiScale_) settings->uiScale = uiScale_->currentData().toInt();
  if (animations_) settings->animations = animations_->isChecked();
  if (snowTheme_) settings->snowTheme = snowTheme_->isChecked();
  settings->customBackground = draft_.customBackground;
  if (!pendingCustomBackground_.isEmpty()
      && settings->customBackground == pendingCustomBackground_)
    customBackgroundCommitted_ = true;
  if (backgroundDim_) settings->backgroundDim = backgroundDim_->value();
  if (backgroundBlur_) settings->backgroundBlur = backgroundBlur_->value();
  if (backgroundFocused_) settings->backgroundFocused = backgroundFocused_->isChecked();
  if (backgroundModel_) settings->backgroundImageModel = backgroundModel_->text().trimmed();
  if (backgroundBaseUrl_) settings->backgroundImageBaseUrl = backgroundBaseUrl_->text().trimmed();
  if (backgroundPrompt_) settings->backgroundImagePrompt = backgroundPrompt_->toPlainText().trimmed();
  {
    QString error;
    const QString committed =
        BackgroundStore::instance().commitSelection(backgroundChoice_, &error);
    if (error.isEmpty()) {
      backgroundError_.clear();
      backgroundChoice_ = committed;
      settings->backgroundImage = committed;
      if (!committed.isEmpty()) {
        const QString resolved = BackgroundStore::instance().resolve(committed);
        if (!resolved.isEmpty()) settings->customBackground = resolved;
      } else if (backgroundImageTouched_) {
        settings->customBackground.clear();
      }
    } else {
      // The previous managed selection remains untouched (and BackgroundStore
      // still points at it); keep it so the app never persists a broken name.
      backgroundError_ = error;
      settings->backgroundImage = draft_.backgroundImage;
    }
  }
  if (sendKey_) settings->sendKey = sendKey_->currentIndex() == 1 ? QStringLiteral("mod-enter")
                                                                  : QStringLiteral("enter");
  if (baseUrl_) settings->baseUrl = baseUrl_->text().trimmed();
  if (model_) settings->model = model_->text().trimmed();
  if (temperature_) settings->temperature = temperature_->value() / 10.0;
  if (maxTokens_) settings->maxTokens = maxTokens_->value();
  if (systemPrompt_) settings->systemPrompt = systemPrompt_->toPlainText();
  if (permissionRead_) settings->permissionRead = permissionRead_->isChecked();
  if (permissionWrite_) settings->permissionWrite = permissionWrite_->isChecked();
  if (permissionCommands_) settings->permissionCommands = permissionCommands_->isChecked();
  if (sandbox_) settings->sandbox = sandbox_->isChecked();
  if (subagentDepth_) settings->subagentDepth = subagentDepth_->value();
  if (subagentMaxLive_) settings->maxLiveSubagents = subagentMaxLive_->value();
  if (subagentMaxTurns_) settings->subagentMaxTurns = subagentMaxTurns_->value();
  if (swarmConcurrent_) settings->swarmMaxConcurrent = swarmConcurrent_->value();
  if (swarmDepth_) settings->swarmMaxDepth = swarmDepth_->value();
  if (swarmBudget_) settings->swarmTokenBudget = swarmBudget_->value();
  if (swarmTimeout_) settings->swarmWorkerTimeoutSec = swarmTimeout_->value();
  if (goalBlockedAfter_) settings->goalBlockedAfterRounds = goalBlockedAfter_->value();
  if (maxToolRounds_) settings->maxToolRounds = maxToolRounds_->value();
  if (maxGoalRounds_) settings->maxGoalRounds = maxGoalRounds_->value();
  if (notifications_) settings->notifications = notifications_->isChecked();
  if (sidebarWidth_) settings->sidebarWidth = sidebarWidth_->value();
  // updateUrl intentionally not editable in Settings (fixed endpoint);
  // any previously saved value is preserved untouched.
  if (!activeEngine_.isEmpty()) settings->agentEngine = activeEngine_;
  if (cliCommand_) settings->cliEngineCommand = cliCommand_->text().trimmed();
  if (claudeModel_) settings->claudeModel = claudeModel_->text().trimmed();
  if (opencodeModel_) settings->opencodeModel = opencodeModel_->text().trimmed();
  if (antigravityModel_) settings->antigravityModel = antigravityModel_->text().trimmed();
  if (claudePath_) settings->claudePath = claudePath_->text().trimmed();
  if (opencodePath_) settings->opencodePath = opencodePath_->text().trimmed();
  if (antigravityPath_) settings->antigravityPath = antigravityPath_->text().trimmed();
  {
    QJsonObject pricing;
    for (const PricingRow &row : pricingRows_) {
      if (!row.host || row.removed || !row.model || !row.input || !row.output || !row.cache) continue;
      const QString model = row.model->text().trimmed();
      if (model.isEmpty()) continue;
      pricing[model] = QJsonObject{{QStringLiteral("input"), row.input->value()},
                                   {QStringLiteral("output"), row.output->value()},
                                   {QStringLiteral("cache"), row.cache->value()}};
    }
    settings->modelPricing = pricing;
  }
  {
    QJsonObject named = settings->namedSecrets;
    for (const QString &name : secretRemoved_) named.remove(name);
    for (auto it = secretDraft_.constBegin(); it != secretDraft_.constEnd(); ++it) {
      named.insert(it.key(), it.value());
    }
    settings->namedSecrets = named;
  }
  if (!claudeKeyEdit_ || !claudeKeyEdit_->text().trimmed().isEmpty()) {
    if (claudeKeyEdit_) settings->claudeApiKey = claudeKeyEdit_->text().trimmed();
  }
  if (opencodeKeyEdit_ && !opencodeKeyEdit_->text().trimmed().isEmpty()) {
    settings->opencodeApiKey = opencodeKeyEdit_->text().trimmed();
  }
  settings->disabledSkills = draft_.disabledSkills;
  settings->skillsInitialized = true;
  if (memoryEnabled_) settings->memoryBank = memoryEnabled_->isChecked();
  if (memoryPaused_) settings->memoryPaused = memoryPaused_->isChecked();
  if (memoryProjectOff_) settings->memoryDisabledProjects = draft_.memoryDisabledProjects;
  if (acpHost_) settings->acpHost = acpHost_->isChecked();
  if (subagents_) settings->subagents = subagents_->isChecked();
  if (swarmEnabled_) settings->swarmEnabled = swarmEnabled_->isChecked();
  if (enableTools_) settings->enableTools = enableTools_->isChecked();
  if (model_) {
    QStringList recent{settings->model};
    for (const QString &name : draft_.recentModels) {
      if (!recent.contains(name)) recent.append(name);
    }
    while (recent.size() > 8) recent.removeLast();
    settings->recentModels = recent;
  }
  if (mcp_) {
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(mcp_->toPlainText().toUtf8(), &parseError);
    if (parseError.error == QJsonParseError::NoError && document.isObject()) {
      QJsonObject servers = document.object();
      const McpOAuthStore store(paths::secretsFile());
      // Migrate any legacy plaintext values first so keys typed in this save
      // replace them instead of being overwritten by the old plaintext value.
      QStringList warnings;
      store.migratePlaintextSecrets(&servers, &warnings);
      for (const QString &warning : warnings)
        logWarn(QStringLiteral("settings: %1").arg(warning));
      for (auto keyIt = mcpApiKeyTouched_.constBegin(); keyIt != mcpApiKeyTouched_.constEnd();
           ++keyIt) {
        const QString name = *keyIt;
        const QString value = mcpApiKeyDraft_.value(name).trimmed();
        if (value.isEmpty()) continue;
        if (!store.setApiKeyForServer(name, value)) {
          logWarn(QStringLiteral("settings: could not store the MCP API key for \"%1\"")
                      .arg(name));
          continue;
        }
        if (servers.contains(name)) {
          QJsonObject entry = servers.value(name).toObject();
          if (entry.value(QStringLiteral("authType")).toString().trimmed().isEmpty())
            entry.insert(QStringLiteral("authType"), QStringLiteral("api-key"));
          servers.insert(name, entry);
        }
      }
      settings->mcpServers = servers;
      mcpApiKeyTouched_.clear();
      mcpApiKeyDraft_.clear();
    } else {
      logWarn(QStringLiteral("settings: ignoring invalid MCP servers JSON: %1")
                  .arg(parseError.error != QJsonParseError::NoError
                           ? parseError.errorString()
                           : QStringLiteral("expected a top-level JSON object")));
    }
  }
}

QString SettingsDialog::apiKey() const
{
  // settings.js draftKey semantics: untouched keeps the stored key, typing
  // replaces it, and the remove action clears it.
  if (keyCleared_) return QString();
  if (keyTouched_ && apiKeyEdit_) return apiKeyEdit_->text().trimmed();
  return apiKey_;
}


QWidget *SettingsDialog::buildSkillsPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("Skills")));
  layout->addWidget(subtitleLabel(
      QStringLiteral("Bundled Agent Skills are copied to your user folder on first run. "
                     "Only names and descriptions enter the system prompt; scripts run only "
                     "through the normal permission prompts.")));
  auto *searchRow = new QHBoxLayout;
  skillsSearch_ = new QLineEdit(page);
  skillsSearch_->setObjectName(QStringLiteral("skillsSearch"));
  skillsSearch_->setProperty("ignoreDirty", true);
  skillsSearch_->setPlaceholderText(QStringLiteral("Search skills…"));
  skillsSearch_->setFixedHeight(32);
  applySearchFieldStyle(skillsSearch_);
  searchRow->addWidget(skillsSearch_, 1);
  auto *addBtn = new QPushButton(QStringLiteral("Add from folder"), page);
  addBtn->setObjectName(QStringLiteral("skillsAddFromFolder"));
  connect(addBtn, &QPushButton::clicked, this, [this] {
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Add skill from folder"));
    if (dir.isEmpty()) return;
    const QFileInfo info(dir);
    if (!QFileInfo(QDir(dir).filePath(QStringLiteral("SKILL.md"))).isFile()) {
      QMessageBox::warning(this, QStringLiteral("Skills"),
                           QStringLiteral("That folder does not contain a SKILL.md file."));
      return;
    }
    const QString dest = QDir(QDir(paths::userDataDir()).filePath(QStringLiteral("skills"))).filePath(info.fileName());
    if (QFileInfo::exists(dest)) {
      QMessageBox::warning(this, QStringLiteral("Skills"),
                           QStringLiteral("A skill named %1 already exists; remove or rename it first.")
                               .arg(info.fileName()));
      return;
    }
    QDir().mkpath(dest);
    QDirIterator copyIt(dir, QDir::Files, QDirIterator::Subdirectories);
    while (copyIt.hasNext()) {
      copyIt.next();
      const QString rel = copyIt.filePath().mid(dir.size() + 1);
      const QString target = QDir(dest).filePath(rel);
      QDir().mkpath(QFileInfo(target).absolutePath());
      QFile::copy(copyIt.filePath(), target);
    }
    clearSkillReportCache();
    refreshSkillsPage();
  });
  searchRow->addWidget(addBtn);
  auto *resetBtn = new QPushButton(QStringLiteral("Reset to bundled"), page);
  resetBtn->setObjectName(QStringLiteral("skillsResetBundled"));
  connect(resetBtn, &QPushButton::clicked, this, [this] {
    installBundledSkills(true);
    clearSkillReportCache();
    refreshSkillsPage();
  });
  searchRow->addWidget(resetBtn);
  skillsInstallAll_ = new QPushButton(QStringLiteral("Install all missing"), page);
  skillsInstallAll_->setObjectName(QStringLiteral("skillsInstallAll"));
  skillsInstallAll_->setEnabled(false);
  connect(skillsInstallAll_, &QPushButton::clicked, this, [this] {
    QVector<SkillRequirementReport> reports;
    for (auto it = skillReports_.constBegin(); it != skillReports_.constEnd(); ++it)
      reports.append(it.value());
    const SkillInstallPlan plan = buildInstallPlan(reports, false);
    installSkillPlan(plan, QStringLiteral("all missing skill requirements"));
  });
  searchRow->addWidget(skillsInstallAll_);
  layout->addLayout(searchRow);
  skillsTokenLabel_ = mutedLabel(QString());
  skillsTokenLabel_->setObjectName(QStringLiteral("skillsTokenCost"));
  layout->addWidget(skillsTokenLabel_);
  skillsPythonLabel_ = mutedLabel(QString());
  skillsPythonLabel_->setObjectName(QStringLiteral("skillsPythonStatus"));
  skillsPythonLabel_->setWordWrap(true);
  layout->addWidget(skillsPythonLabel_);
  skillsInstallStatus_ = mutedLabel(QString());
  skillsInstallStatus_->setObjectName(QStringLiteral("skillsInstallStatus"));
  skillsInstallStatus_->setWordWrap(true);
  layout->addWidget(skillsInstallStatus_);
  skillsHost_ = new QWidget(page);
  skillsHost_->setObjectName(QStringLiteral("skillsList"));
  skillsLayout_ = new QVBoxLayout(skillsHost_);
  skillsLayout_->setContentsMargins(0, 8, 0, 0);
  skillsLayout_->setSpacing(8);
  layout->addWidget(skillsHost_);
  layout->addStretch(1);
  auto *installManager = SkillInstallManager::instance();
  connect(installManager, &SkillInstallManager::installingChanged, this,
          [this](bool installing) {
            if (installing && skillsInstallAll_) skillsInstallAll_->setEnabled(false);
          });
  connect(installManager, &SkillInstallManager::progressChanged, this,
          [this](const QString &step) {
            if (skillsInstallStatus_) skillsInstallStatus_->setText(step);
          });
  connect(installManager, &SkillInstallManager::finished, this,
          [this](const QString &label, bool ok, const QString &message, const QString &log) {
            if (skillsInstallStatus_) {
              skillsInstallStatus_->setText(
                  ok ? QStringLiteral("Installed requirements for %1.").arg(label)
                     : QStringLiteral("Some requirements for %1 could not be installed.")
                           .arg(label));
            }
            if (!ok) {
              QMessageBox::warning(
                  this, QStringLiteral("Install requirements"),
                  (message.isEmpty() ? QStringLiteral("Some requirements could not be installed.")
                                     : message)
                      + QStringLiteral("\n\n") + log.right(6000));
            }
            clearSkillReportCache();
            refreshSkillsPage();
          });
  if (installManager->isInstalling()) {
    skillsInstallStatus_->setText(
        installManager->currentProgress().isEmpty()
            ? QStringLiteral("Installing requirements for %1…").arg(installManager->currentLabel())
            : installManager->currentProgress());
  }
  connect(skillsSearch_, &QLineEdit::textChanged, this, [this](const QString &) {
    for (QWidget *row : skillsHost_->findChildren<QWidget *>(QStringLiteral("skillRow"), Qt::FindChildrenRecursively))
      row->setVisible(skillsSearch_->text().trimmed().isEmpty()
                      || row->property("searchText").toString().contains(skillsSearch_->text().trimmed(), Qt::CaseInsensitive));
  });
  QVBoxLayout *suggested = addSection(
      layout, QStringLiteral("Suggested skills"),
      QStringLiteral("Drafted after a successful task. Nothing is enabled until you accept it."));
  skillSuggestionsHost_ = new QWidget(page);
  skillSuggestionsLayout_ = new QVBoxLayout(skillSuggestionsHost_);
  skillSuggestionsLayout_->setContentsMargins(12, 4, 8, 8);
  skillSuggestionsLayout_->setSpacing(6);
  skillSuggestionsLayout_->addWidget(mutedLabel(QStringLiteral("No skill suggestions yet.")));
  suggested->addWidget(skillSuggestionsHost_);
  QTimer::singleShot(0, this, [this] { refreshSkillSuggestions(); });

  refreshSkillsPage();
  return page;
}

void SettingsDialog::refreshSkillSuggestions()
{
  if (!service_ || !service_->isConnected()) return;
  service_->request(QStringLiteral("skill_suggestions"),
                    QJsonObject{{QStringLiteral("status"), QStringLiteral("pending")}},
                    [this](bool ok, const QJsonObject &reply) {
    if (!ok || !reply.value(QStringLiteral("ok")).toBool()) return;
    rebuildSkillSuggestions(reply.value(QStringLiteral("result")).toObject()
                                .value(QStringLiteral("suggestions")).toArray());
  });
}

void SettingsDialog::rebuildSkillSuggestions(const QJsonArray &suggestions)
{
  if (!skillSuggestionsLayout_) return;
  while (QLayoutItem *item = skillSuggestionsLayout_->takeAt(0)) {
    if (item->widget()) item->widget()->deleteLater();
    delete item;
  }
  if (suggestions.isEmpty()) {
    skillSuggestionsLayout_->addWidget(mutedLabel(QStringLiteral("No skill suggestions yet.")));
    return;
  }
  for (const QJsonValue &value : suggestions) {
    const QJsonObject suggestion = value.toObject();
    auto *row = new QWidget(skillSuggestionsHost_);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);
    auto *label = new QLabel(suggestion.value(QStringLiteral("title")).toString(), row);
    label->setFont(uiFont(12));
    rowLayout->addWidget(label, 1);
    const QString id = suggestion.value(QStringLiteral("id")).toString();
    auto decide = [this, id](bool accept) {
      if (!service_ || !service_->isConnected()) return;
      service_->request(QStringLiteral("skill_suggestion_decide"),
                        QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("accept"), accept}},
                        [this](bool ok, const QJsonObject &) {
        if (ok) {
          emit toastRequested(QStringLiteral("Skill suggestion updated"), false);
          emit skillsChanged();
          refreshSkillsPage();
        }
        refreshSkillSuggestions();
      });
    };
    auto *accept = new QPushButton(QStringLiteral("Accept"), row);
    accept->setCursor(Qt::PointingHandCursor);
    connect(accept, &QPushButton::clicked, this, [decide] { decide(true); });
    auto *reject = new QPushButton(QStringLiteral("Reject"), row);
    reject->setCursor(Qt::PointingHandCursor);
    connect(reject, &QPushButton::clicked, this, [decide] { decide(false); });
    rowLayout->addWidget(accept);
    rowLayout->addWidget(reject);
    skillSuggestionsLayout_->addWidget(row);
  }
}

void SettingsDialog::refreshSkillsPage()
{
  if (!skillsLayout_) return;
  while (QLayoutItem *item = skillsLayout_->takeAt(0)) {
    if (QWidget *w = item->widget()) {
      w->hide();
      w->setParent(nullptr);
      w->deleteLater();
    }
    delete item;
  }
  const QVector<Skill> skills = discoverSkills(workspaceRoot_, draft_.disabledSkills, true);
  skillsTokenLabel_->setText(QStringLiteral("System prompt cost: %1 tokens (names + descriptions only)")
                                 .arg(skillsPromptTokens(discoverSkills(workspaceRoot_, draft_.disabledSkills))));
  const QString python = skillRuntimePython();
  if (skillRuntimeReady()) {
    skillsPythonLabel_->setText(
        QStringLiteral("Skill runtime: %1 (managed Python venv + Node packages)")
            .arg(paths::skillVenvDir()));
  } else if (python.isEmpty()) {
    skillsPythonLabel_->setText(
        QStringLiteral("System Python (python3) was not found — skills that run Python "
                       "scripts need it installed."));
  } else {
    skillsPythonLabel_->setText(
        QStringLiteral("Python: %1 — the managed skill runtime is created when you install "
                       "requirements.").arg(python));
  }
  for (const Skill &skill : skills) {
    const QString scope = skill.source == QStringLiteral("project")
        ? QStringLiteral("project") : QStringLiteral("global");
    const SkillUsage usage = skillUsage(skill.name, workspaceRoot_);
    const QVector<SkillVersion> versions = skillVersions(skill.name, scope, workspaceRoot_);
    int activeVersionIndex = -1;
    for (int i = 0; i < versions.size(); ++i) {
      if (versions.at(i).active) { activeVersionIndex = i; break; }
    }
    auto *row = new QFrame(skillsHost_);
    row->setObjectName(QStringLiteral("skillRow"));
    row->setProperty("skillName", skill.name);
    row->setProperty("searchText", skill.name + QLatin1Char(' ') + skill.description + QLatin1Char(' ')
                                     + skill.source + (skill.retired ? QStringLiteral(" retired") : QString()));
    row->setStyleSheet(QStringLiteral("QFrame{background:transparent;border:1px solid rgba(128,128,128,0.25);border-radius:8px;}"));
    auto *rowLayout = new QVBoxLayout(row);
    rowLayout->setContentsMargins(12, 8, 12, 8);
    rowLayout->setSpacing(4);
    auto *top = new QHBoxLayout;
    auto *name = new QLabel(skill.name, row);
    name->setFont(uiFont(13, QFont::DemiBold));
    top->addWidget(name);
    auto *source = new QLabel(skill.source + (skill.retired ? QStringLiteral(" · retired") : QString()),
                              row);
    source->setObjectName(QStringLiteral("skillSourceLabel"));
    source->setStyleSheet(QStringLiteral("color:#8a8a8a;font-size:11px;"));
    top->addWidget(source);
    top->addStretch(1);
    auto *toggle = new QCheckBox(QStringLiteral("On"), row);
    toggle->setObjectName(QStringLiteral("skillToggle"));
    // Rows are rebuilt on every toggle/search, so this widget must never be
    // tracked by the baseline snapshot (its old pointer would dangle).
    // Disabled skills are compared through specialState() instead.
    toggle->setProperty("ignoreDirty", true);
    toggle->setChecked(skill.enabled);
    toggle->setEnabled(!skill.retired);
    connect(toggle, &QCheckBox::toggled, this, [this, name = skill.name](bool on) {
      QStringList disabled = draft_.disabledSkills;
      const QString key = name.toLower();
      if (on) disabled.removeAll(key);
      else if (!disabled.contains(key)) disabled.append(key);
      draft_.disabledSkills = disabled;
      draft_.skillsInitialized = true;
      refreshSkillsPage();
      updateDirtyState();
    });
    top->addWidget(toggle);
    auto *view = new QPushButton(QStringLiteral("View SKILL.md"), row);
    view->setObjectName(QStringLiteral("skillViewButton"));
    connect(view, &QPushButton::clicked, this, [this, skill] {
      QDialog dialog(this);
      dialog.setWindowTitle(skill.name + QStringLiteral(" — SKILL.md"));
      dialog.resize(760, 620);
      auto *dlgLayout = new QVBoxLayout(&dialog);
      auto *viewer = new QPlainTextEdit(&dialog);
      viewer->setObjectName(QStringLiteral("skillViewer"));
      viewer->setReadOnly(true);
      viewer->setPlainText(loadSkillBody(skill));
      dlgLayout->addWidget(viewer);
      dialog.exec();
    });
    top->addWidget(view);
    auto *edit = new QPushButton(QStringLiteral("Edit"), row);
    edit->setObjectName(QStringLiteral("skillEditButton"));
    connect(edit, &QPushButton::clicked, this, [this, skill] {
      const QString body = loadSkillBody(skill);
      SkillDraft draft;
      draft.name = skill.name;
      draft.title = skill.name;
      draft.description = skill.description;
      draft.body = body;
      SkillDraftDialog dialog(this);
      dialog.setDraft(draft, body, workspaceRoot_, draft_.disabledSkills,
                      QStringLiteral("Edit skill: %1").arg(skill.name),
                      QStringLiteral("Edited"));
      connect(&dialog, &SkillDraftDialog::installed, this, [this](const QString &name) {
        emit toastRequested(QStringLiteral("Skill saved: %1").arg(name), false);
        emit skillsChanged();
      });
      dialog.exec();
      clearSkillReportCache();
      refreshSkillsPage();
    });
    top->addWidget(edit);
    if (activeVersionIndex > 0) {
      auto *undo = new QPushButton(QStringLiteral("Undo version"), row);
      undo->setObjectName(QStringLiteral("skillUndoVersionButton"));
      connect(undo, &QPushButton::clicked, this, [this, name = skill.name, scope] {
        QString error;
        if (undoSkillVersion(name, scope, workspaceRoot_, draft_.disabledSkills, &error)) {
          emit toastRequested(QStringLiteral("Restored the previous version of %1").arg(name), false);
          emit skillsChanged();
        } else {
          emit toastRequested(error, true);
        }
        refreshSkillsPage();
      });
      top->addWidget(undo);
    }
    if (!versions.isEmpty()) {
      auto *history = new QPushButton(QStringLiteral("Versions (%1)").arg(versions.size()), row);
      history->setObjectName(QStringLiteral("skillHistoryButton"));
      connect(history, &QPushButton::clicked, this, [this, versions, name = skill.name] {
        QDialog dialog(this);
        dialog.setWindowTitle(name + QStringLiteral(" — versions"));
        dialog.resize(700, 480);
        auto *dlgLayout = new QVBoxLayout(&dialog);
        auto *viewer = new QPlainTextEdit(&dialog);
        viewer->setObjectName(QStringLiteral("skillHistoryViewer"));
        viewer->setReadOnly(true);
        viewer->setFont(codeFont(11));
        QStringList lines;
        for (const SkillVersion &version : versions) {
          const QString when = version.at > 0
              ? QDateTime::fromMSecsSinceEpoch(version.at).toString(Qt::ISODate)
              : QStringLiteral("unknown time");
          lines << QStringLiteral("v%1%2 — %3 — %4")
                       .arg(version.version)
                       .arg(version.active ? QStringLiteral(" (active)") : QString())
                       .arg(version.note.isEmpty() ? QStringLiteral("no note") : version.note, when);
          lines << QStringLiteral("  %1 characters").arg(version.body.size());
        }
        viewer->setPlainText(lines.join(QLatin1Char('\n')));
        dlgLayout->addWidget(viewer, 1);
        auto *close = new QPushButton(QStringLiteral("Close"), &dialog);
        close->setObjectName(QStringLiteral("skillHistoryCloseButton"));
        connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
        dlgLayout->addWidget(close, 0, Qt::AlignRight);
        dialog.exec();
      });
      top->addWidget(history);
    }
    if (skill.retired) {
      auto *restore = new QPushButton(QStringLiteral("Restore"), row);
      restore->setObjectName(QStringLiteral("skillRestoreButton"));
      connect(restore, &QPushButton::clicked, this, [this, name = skill.name, scope] {
        QString error;
        if (!retireSkill(name, scope, workspaceRoot_, false, draft_.disabledSkills, &error)) {
          emit toastRequested(error, true);
          return;
        }
        emit toastRequested(QStringLiteral("Restored skill: %1").arg(name), false);
        emit skillsChanged();
        refreshSkillsPage();
      });
      top->addWidget(restore);
    } else {
      auto *retire = new QPushButton(QStringLiteral("Retire"), row);
      retire->setObjectName(QStringLiteral("skillRetireButton"));
      connect(retire, &QPushButton::clicked, this, [this, name = skill.name, scope] {
        if (QMessageBox::question(this, QStringLiteral("Retire skill"),
                                  QStringLiteral("Retire \"%1\"? It will be hidden from agents "
                                                 "and OpenCode; you can restore it here later.")
                                      .arg(name))
            != QMessageBox::Yes)
          return;
        QString error;
        if (!retireSkill(name, scope, workspaceRoot_, true, draft_.disabledSkills, &error)) {
          emit toastRequested(error, true);
          return;
        }
        emit toastRequested(QStringLiteral("Retired skill: %1").arg(name), false);
        emit skillsChanged();
        refreshSkillsPage();
      });
      top->addWidget(retire);
    }
    auto *openFolder = new QPushButton(QStringLiteral("Open folder"), row);
    openFolder->setObjectName(QStringLiteral("skillOpenFolder"));
    connect(openFolder, &QPushButton::clicked, this, [skill] {
      QDesktopServices::openUrl(QUrl::fromLocalFile(skill.folderPath));
    });
    top->addWidget(openFolder);
    rowLayout->addLayout(top);
    auto *desc = new QLabel(skill.description.isEmpty() ? QStringLiteral("(no description)") : skill.description, row);
    desc->setWordWrap(true);
    desc->setStyleSheet(QStringLiteral("color:#b8b8b8;font-size:12px;"));
    rowLayout->addWidget(desc);
    if (usage.uses > 0 || usage.failures > 0) {
      auto *usageLabel = new QLabel(
          QStringLiteral("Used %1 time%2 · %3 failure%4")
              .arg(usage.uses)
              .arg(usage.uses == 1 ? QString() : QStringLiteral("s"))
              .arg(usage.failures)
              .arg(usage.failures == 1 ? QString() : QStringLiteral("s")),
          row);
      usageLabel->setObjectName(QStringLiteral("skillUsageLabel"));
      usageLabel->setStyleSheet(QStringLiteral("color:#9a9a9a;font-size:11px;"));
      rowLayout->addWidget(usageLabel);
    }
    if (skillNeedsAttention(usage)) {
      auto *attention = new QLabel(skillAttentionOffer(usage), row);
      attention->setObjectName(QStringLiteral("skillAttentionLabel"));
      attention->setWordWrap(true);
      attention->setStyleSheet(QStringLiteral("color:#fca5a5;font-size:11px;"));
      rowLayout->addWidget(attention);
    }
    if (!skillReports_.contains(skill.name)) {
      auto *checking = new QLabel(QStringLiteral("Checking requirements…"), row);
      checking->setObjectName(QStringLiteral("skillRequirementsChecking"));
      checking->setStyleSheet(QStringLiteral("color:#8a8a8a;font-size:11px;"));
      rowLayout->addWidget(checking);
    } else {
      const SkillRequirementReport report = skillReports_.value(skill.name);
      const QStringList missingRequired = report.missingRequiredLabels();
      const QStringList missingOptional = report.missingOptionalLabels();
      if (!missingRequired.isEmpty() || !missingOptional.isEmpty()) {
        auto *reqRow = new QHBoxLayout;
        auto *reqText = new QWidget(row);
        auto *reqTextLayout = new QVBoxLayout(reqText);
        reqTextLayout->setContentsMargins(0, 0, 0, 0);
        reqTextLayout->setSpacing(2);
        if (!missingRequired.isEmpty()) {
          auto *needs = new QLabel(
              QStringLiteral("Missing requirements: ")
                  + missingRequired.join(QStringLiteral(", ")), reqText);
          needs->setObjectName(QStringLiteral("skillRequirementsMissing"));
          needs->setWordWrap(true);
          needs->setStyleSheet(QStringLiteral("color:#fca5a5;font-size:11px;"));
          reqTextLayout->addWidget(needs);
        }
        if (!missingOptional.isEmpty()) {
          auto *optional = new QLabel(
              QStringLiteral("Optional (not installed): ")
                  + missingOptional.join(QStringLiteral(", ")), reqText);
          optional->setObjectName(QStringLiteral("skillRequirementsOptional"));
          optional->setWordWrap(true);
          optional->setStyleSheet(QStringLiteral("color:#8a8a8a;font-size:11px;"));
          reqTextLayout->addWidget(optional);
        }
        reqRow->addWidget(reqText, 1);
        if (!missingRequired.isEmpty()) {
          auto *installBtn = new QPushButton(QStringLiteral("Install"), row);
          installBtn->setObjectName(QStringLiteral("skillInstallButton"));
          installBtn->setEnabled(!SkillInstallManager::instance()->isInstalling());
          const SkillRequirementReport reportCopy = report;
          connect(installBtn, &QPushButton::clicked, this, [this, reportCopy, name = skill.name] {
            const SkillInstallPlan plan =
                buildInstallPlan(QVector<SkillRequirementReport>{reportCopy}, false);
            installSkillPlan(plan, name);
          });
          reqRow->addWidget(installBtn, 0, Qt::AlignTop);
        }
        rowLayout->addLayout(reqRow);
      }
    }
    skillsLayout_->addWidget(row);
    const QString query = skillsSearch_ ? skillsSearch_->text().trimmed() : QString();
    row->setVisible(query.isEmpty() || row->property("searchText").toString().contains(query, Qt::CaseInsensitive));
  }
  if (skills.isEmpty()) {
    auto *empty = mutedLabel(QStringLiteral("No skills discovered."));
    skillsLayout_->addWidget(empty);
  }
  bool anyInstallableMissing = false;
  for (const SkillRequirementReport &report : skillReports_) {
    if (!report.missingRequiredLabels().isEmpty()) {
      anyInstallableMissing = true;
      break;
    }
  }
  if (skillsInstallAll_)
    skillsInstallAll_->setEnabled(anyInstallableMissing
                                  && !SkillInstallManager::instance()->isInstalling());
  startSkillsRequirementCheck(skills);
}

void SettingsDialog::clearSkillReportCache()
{
  ++skillsReportGeneration_;
  skillReports_.clear();
  skillsCheckPending_ = true;
}

void SettingsDialog::startSkillsRequirementCheck(const QVector<Skill> &skills)
{
  bool needCheck = false;
  for (const Skill &skill : skills) {
    if (!skillReports_.contains(skill.name)) {
      needCheck = true;
      break;
    }
  }
  if (!needCheck) return;
  if (skillsRequirementsWatcher_) {
    skillsCheckPending_ = true;
    return;
  }
  const int generation = skillsReportGeneration_;
  auto *watcher = new QFutureWatcher<QVector<SkillRequirementReport>>(this);
  skillsRequirementsWatcher_ = watcher;
  connect(watcher, &QFutureWatcher<QVector<SkillRequirementReport>>::finished, this,
          [this, watcher, generation] {
            const QVector<SkillRequirementReport> reports = watcher->result();
            watcher->deleteLater();
            if (skillsRequirementsWatcher_ == watcher) skillsRequirementsWatcher_ = nullptr;
            if (generation == skillsReportGeneration_) {
              for (const SkillRequirementReport &report : reports)
                skillReports_.insert(report.skillName, report);
            }
            skillsCheckPending_ = false;
            refreshSkillsPage();
          });
  watcher->setFuture(QtConcurrent::run([skills] { return checkSkillRequirements(skills); }));
}

void SettingsDialog::installSkillPlan(const SkillInstallPlan &plan, const QString &label)
{
  auto *manager = SkillInstallManager::instance();
  if (manager->isInstalling()) {
    QMessageBox::information(this, QStringLiteral("Install requirements"),
                             QStringLiteral("An installation is already running in the background."));
    return;
  }
  if (plan.isEmpty()) {
    QMessageBox::information(this, QStringLiteral("Install requirements"),
                             QStringLiteral("No automatic installer is available for the "
                                            "missing requirements (or they are already installed)."));
    return;
  }
  const bool hasAutomaticSteps = !plan.systemPackages.isEmpty() || !plan.pythonPackages.isEmpty()
      || !plan.nodePackages.isEmpty() || !plan.browsers.isEmpty();
  if (!hasAutomaticSteps && !plan.unmanagedSystem.isEmpty()) {
    QMessageBox::information(
        this, QStringLiteral("Install requirements"),
        QStringLiteral("No automatic installer is available on this system. Install these "
                       "tools manually:\n\n%1")
            .arg(plan.manualCommands()));
    return;
  }
  QStringList details{QStringLiteral("Install the following for %1:").arg(label), QString()};
  for (const QString &line : plan.summaryLines())
    details << QStringLiteral("• ") + line;
  details << QString();
  if (!plan.packageManager.isEmpty() && !plan.systemPackages.isEmpty()) {
    details << QStringLiteral("System packages will be installed with %1 (administrator "
                              "permission may be requested).").arg(plan.packageManager);
  }
  const QString manual = plan.manualCommands();
  if (!manual.isEmpty()) {
    details << QString() << QStringLiteral("Manual commands:") << manual;
  }
  details << QString()
          << QStringLiteral("Installation runs in the background. You can close Settings and "
                            "keep working; you will be notified when it finishes.")
          << QString() << QStringLiteral("Continue?");
  if (QMessageBox::question(this, QStringLiteral("Install requirements"),
                            details.join(QLatin1Char('\n')))
      != QMessageBox::Yes)
    return;

  if (skillsInstallStatus_)
    skillsInstallStatus_->setText(QStringLiteral("Installing requirements for %1…").arg(label));
  if (skillsInstallAll_) skillsInstallAll_->setEnabled(false);
  if (!manager->start(plan, label)) {
    QMessageBox::information(this, QStringLiteral("Install requirements"),
                             QStringLiteral("An installation is already running in the background."));
  }
}

QString SettingsDialog::memoryDbPath() const
{
  if (workspaceRoot_.trimmed().isEmpty())
    return MemoryStore::databasePathFor(QString(), true);
  return MemoryStore::databasePathFor(workspaceRoot_);
}

QString SettingsDialog::memoryScope() const
{
  if (workspaceRoot_.trimmed().isEmpty()) return QStringLiteral("global");
  return MemoryStore::projectScope(workspaceRoot_);
}

QWidget *SettingsDialog::buildMemoryPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);
  layout->addWidget(titleLabel(QStringLiteral("Memory")));
  layout->addWidget(subtitleLabel(
      QStringLiteral("Facts live only on this computer in a local SQLite graph "
                     "(.lazycoder/memory.sqlite for this project, or the app data folder for "
                     "global facts). Keys, passwords and tokens are never stored. Recalled "
                     "facts are sent to your configured model provider as context.")));

  QVBoxLayout *behavior = addSection(
      layout, QStringLiteral("Behavior"),
      QStringLiteral("What LazyCoder remembers and recalls for this project."));
  memoryEnabled_ = new SwitchButton(page);
  memoryEnabled_->setObjectName(QStringLiteral("memoryEnabled"));
  memoryEnabled_->setAccessibleName(QStringLiteral("Remember project facts"));
  memoryEnabled_->initChecked(draft_.memoryBank);
  addSettingRow(behavior, 9, QStringLiteral("Remember project facts"),
                QStringLiteral("\"Remember ...\" statements and your corrections are saved, and "
                               "relevant facts are recalled into later sessions."),
                memoryEnabled_);

  memoryPaused_ = new SwitchButton(page);
  memoryPaused_->setObjectName(QStringLiteral("memoryPaused"));
  memoryPaused_->setAccessibleName(QStringLiteral("Pause memory"));
  memoryPaused_->initChecked(draft_.memoryPaused);
  addSettingRow(behavior, 9, QStringLiteral("Pause memory"),
                QStringLiteral("Stop recalling and learning facts without deleting anything."),
                memoryPaused_);

  memoryProjectOff_ = new SwitchButton(page);
  memoryProjectOff_->setObjectName(QStringLiteral("memoryProjectOff"));
  memoryProjectOff_->setAccessibleName(QStringLiteral("Turn off memory for this project"));
  const QString projectRoot = QDir::cleanPath(workspaceRoot_.trimmed());
  const bool projectOff = !projectRoot.isEmpty()
      && draft_.memoryDisabledProjects.contains(projectRoot);
  memoryProjectOff_->initChecked(projectOff);
  if (projectRoot.isEmpty()) {
    memoryProjectOff_->setEnabled(false);
    memoryProjectOff_->setToolTip(QStringLiteral("Open a project to disable memory per project."));
  }
  connect(memoryProjectOff_, &QAbstractButton::toggled, this, [this, projectRoot](bool off) {
    if (projectRoot.isEmpty()) return;
    draft_.memoryDisabledProjects.removeAll(projectRoot);
    if (off) draft_.memoryDisabledProjects.append(projectRoot);
  });
  addSettingRow(behavior, 9, QStringLiteral("Turn off for this project"),
                projectRoot.isEmpty()
                    ? QStringLiteral("Open a project to disable memory for it.")
                    : QStringLiteral("Project: %1").arg(projectRoot),
                memoryProjectOff_);

  QVBoxLayout *facts = addSection(
      layout, QStringLiteral("Stored facts"),
      QStringLiteral("Search active and closed facts. Fact edits, deletes and exports apply "
                     "immediately; the switches above are saved with Save changes."));
  auto *toolbar = new QHBoxLayout;
  toolbar->setContentsMargins(0, 8, 0, 8);
  toolbar->setSpacing(8);
  memorySearch_ = new QLineEdit(page);
  memorySearch_->setObjectName(QStringLiteral("memorySearch"));
  memorySearch_->setProperty("ignoreDirty", true);
  memorySearch_->setPlaceholderText(QStringLiteral("Search facts by name, text or type…"));
  memorySearch_->setClearButtonEnabled(true);
  memorySearch_->setFixedHeight(32);
  applySearchFieldStyle(memorySearch_);
  connect(memorySearch_, &QLineEdit::textChanged, this,
          [this](const QString &) { refreshMemoryPage(); });
  toolbar->addWidget(memorySearch_, 1);
  memoryShowClosed_ = new QCheckBox(QStringLiteral("Show closed / history"), page);
  memoryShowClosed_->setObjectName(QStringLiteral("memoryShowClosed"));
  memoryShowClosed_->setProperty("ignoreDirty", true);
  connect(memoryShowClosed_, &QCheckBox::toggled, this,
          [this](bool) { refreshMemoryPage(); });
  toolbar->addWidget(memoryShowClosed_);

  auto *exportButton = new QPushButton(QStringLiteral("Export…"), page);
  exportButton->setObjectName(QStringLiteral("memoryExport"));
  connect(exportButton, &QPushButton::clicked, this, [this] {
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Export memory"), QStringLiteral("memory-export.json"),
        QStringLiteral("JSON (*.json)"));
    if (path.isEmpty()) return;
    MemoryStore store(memoryDbPath(), memoryScope());
    QString error;
    if (!store.open(&error)) {
      QMessageBox::warning(this, QStringLiteral("Memory"),
                           QStringLiteral("Could not open the memory store: %1").arg(error));
      return;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
      QMessageBox::warning(this, QStringLiteral("Memory"),
                           QStringLiteral("Could not write %1: %2").arg(path, file.errorString()));
      return;
    }
    file.write(store.exportJson(memoryScope(), true).toUtf8());
    if (!file.commit()) {
      QMessageBox::warning(this, QStringLiteral("Memory"),
                           QStringLiteral("Could not save %1: %2").arg(path, file.errorString()));
      return;
    }
    emit toastRequested(QStringLiteral("Exported memory to %1").arg(path), false);
  });
  toolbar->addWidget(exportButton);

  auto *forgetAllButton = new QPushButton(QStringLiteral("Forget all…"), page);
  forgetAllButton->setObjectName(QStringLiteral("memoryForgetAll"));
  connect(forgetAllButton, &QPushButton::clicked, this, [this] {
    const QString scopeLabel = workspaceRoot_.trimmed().isEmpty()
        ? QStringLiteral("global memory") : QStringLiteral("this project's memory");
    if (QMessageBox::question(this, QStringLiteral("Forget all memory"),
                              QStringLiteral("Close every active fact in %1? History is "
                                             "retained for export until deleted.").arg(scopeLabel),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Yes) {
      return;
    }
    MemoryStore store(memoryDbPath(), memoryScope());
    QString error;
    if (!store.open(&error)) {
      QMessageBox::warning(this, QStringLiteral("Memory"),
                           QStringLiteral("Could not open the memory store: %1").arg(error));
      return;
    }
    const int closed = store.forgetAll(memoryScope(), &error);
    refreshMemoryPage();
    emit toastRequested(QStringLiteral("Forgot %1 memory fact(s)").arg(closed), false);
  });
  toolbar->addWidget(forgetAllButton);
  facts->addLayout(toolbar);

  memoryStatus_ = mutedLabel(QString());
  memoryStatus_->setObjectName(QStringLiteral("memoryStatus"));
  facts->addWidget(memoryStatus_);
  memoryListHost_ = new QWidget(page);
  memoryListHost_->setObjectName(QStringLiteral("memoryList"));
  memoryListLayout_ = new QVBoxLayout(memoryListHost_);
  memoryListLayout_->setContentsMargins(0, 8, 0, 0);
  memoryListLayout_->setSpacing(8);
  facts->addWidget(memoryListHost_);
  layout->addStretch(1);
  refreshMemoryPage();
  return page;
}

void SettingsDialog::refreshMemoryPage()
{
  if (!memoryListLayout_ || !memoryStatus_) return;
  while (QLayoutItem *item = memoryListLayout_->takeAt(0)) {
    if (QWidget *widget = item->widget()) {
      widget->hide();
      widget->setParent(nullptr);
      widget->deleteLater();
    }
    delete item;
  }
  const QString dbPath = memoryDbPath();
  const QString scope = memoryScope();
  MemoryStore store(dbPath, scope);
  QString error;
  if (!store.open(&error)) {
    memoryStatus_->setText(QStringLiteral("Could not open the memory store at %1: %2")
                               .arg(QDir::toNativeSeparators(dbPath), error));
    return;
  }
  const int activeCount = store.activeFacts(scope, 2000, true).size();
  const QString query = memorySearch_ ? memorySearch_->text().trimmed() : QString();
  const bool includeClosed = memoryShowClosed_ && memoryShowClosed_->isChecked();
  const QVector<MemoryNode> nodes = store.search(query, scope, includeClosed, 200);
  QStringList statusParts;
  statusParts << QStringLiteral("%1 active fact(s) in this scope").arg(activeCount);
  if (includeClosed) statusParts << QStringLiteral("showing closed history");
  if (query.isEmpty()) statusParts << QStringLiteral("%1 shown").arg(nodes.size());
  statusParts << QStringLiteral("stored locally at %1").arg(QDir::toNativeSeparators(dbPath));
  memoryStatus_->setText(statusParts.join(QStringLiteral(" · ")));

  if (nodes.isEmpty()) {
    auto *empty = mutedLabel(query.isEmpty()
                                 ? QStringLiteral("No memory facts yet.")
                                 : QStringLiteral("No memory facts match this search."));
    empty->setObjectName(QStringLiteral("memoryEmpty"));
    memoryListLayout_->addWidget(empty);
    return;
  }

  for (const MemoryNode &node : nodes) {
    auto *row = new QFrame(memoryListHost_);
    row->setObjectName(QStringLiteral("memoryRow"));
    row->setProperty("memoryId", double(node.id));
    row->setProperty("memoryName", node.name);
    row->setProperty("memoryActive", node.active());
    row->setProperty("searchText",
                     node.name + QLatin1Char(' ') + node.data + QLatin1Char(' ') + node.type);
    row->setStyleSheet(QStringLiteral(
        "QFrame{background:transparent;border:1px solid rgba(128,128,128,0.25);border-radius:8px;}"));
    auto *rowLayout = new QVBoxLayout(row);
    rowLayout->setContentsMargins(12, 8, 12, 8);
    rowLayout->setSpacing(4);
    auto *top = new QHBoxLayout;
    top->setSpacing(6);
    auto *type = new QLabel(node.type, row);
    {
      const QColor &highlight = theme().violet;
      type->setStyleSheet(QStringLiteral(
          "color:%1;border:1px solid rgba(%2,%3,%4,0.35);border-radius:4px;"
          "padding:1px 5px;font-size:10px;")
                              .arg(highlight.name(QColor::HexRgb))
                              .arg(highlight.red())
                              .arg(highlight.green())
                              .arg(highlight.blue()));
    }
    type->setTextFormat(Qt::PlainText);
    top->addWidget(type);
    auto *name = new QLabel(node.name, row);
    name->setFont(uiFont(13, QFont::DemiBold));
    name->setTextFormat(Qt::PlainText);
    top->addWidget(name);
    const bool globalFact = node.scope == QStringLiteral("global");
    auto *scopeLabel = new QLabel(globalFact ? QStringLiteral("global")
                                             : QStringLiteral("this project"), row);
    scopeLabel->setStyleSheet(QStringLiteral("color:#8a8a8a;font-size:11px;"));
    top->addWidget(scopeLabel);
    auto *stateLabel = new QLabel(node.active() ? QStringLiteral("active") : QStringLiteral("closed"), row);
    stateLabel->setStyleSheet(node.active() ? QStringLiteral("color:#86efac;font-size:11px;")
                                            : QStringLiteral("color:#fca5a5;font-size:11px;"));
    top->addWidget(stateLabel);
    top->addStretch(1);

    auto *why = new QPushButton(QStringLiteral("Why"), row);
    why->setObjectName(QStringLiteral("memoryWhyButton"));
    auto *whyLabel = new QLabel(row);
    whyLabel->setObjectName(QStringLiteral("memoryWhy"));
    whyLabel->setWordWrap(true);
    whyLabel->setTextFormat(Qt::PlainText);
    whyLabel->setStyleSheet(QStringLiteral("color:#b8b8b8;font-size:11px;"));
    whyLabel->hide();
    const qint64 whyId = node.id;
    connect(why, &QPushButton::clicked, this, [whyLabel, whyId, this] {
      MemoryStore lookup(memoryDbPath(), memoryScope());
      if (lookup.open()) whyLabel->setText(lookup.explain(whyId));
      whyLabel->setVisible(!whyLabel->isVisible());
    });
    top->addWidget(why);

    auto *edit = new QPushButton(QStringLiteral("Edit"), row);
    edit->setObjectName(QStringLiteral("memoryEditButton"));
    connect(edit, &QPushButton::clicked, this, [this, node] {
      bool ok = false;
      const QString text = QInputDialog::getMultiLineText(
          this, QStringLiteral("Edit memory fact"),
          QStringLiteral("%1 (%2)").arg(node.name, node.type), node.data, &ok);
      if (!ok) return;
      const QString trimmed = text.trimmed();
      if (trimmed.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Memory"),
                             QStringLiteral("A memory fact cannot be empty. Delete it instead."));
        return;
      }
      MemoryStore editStore(memoryDbPath(), memoryScope());
      QString error;
      if (!editStore.open(&error)) {
        QMessageBox::warning(this, QStringLiteral("Memory"),
                             QStringLiteral("Could not open the memory store: %1").arg(error));
        return;
      }
      if (editStore.edit(node.id, trimmed, node.type, node.name,
                         QStringLiteral("edited in Settings > Memory"), &error) < 0) {
        QMessageBox::warning(this, QStringLiteral("Memory"),
                             QStringLiteral("Could not update the fact: %1").arg(error));
        return;
      }
      refreshMemoryPage();
      emit toastRequested(QStringLiteral("Updated memory fact %1").arg(node.name), false);
    });
    top->addWidget(edit);

    auto *remove = new QPushButton(QStringLiteral("Delete"), row);
    remove->setObjectName(QStringLiteral("memoryDeleteButton"));
    connect(remove, &QPushButton::clicked, this, [this, node] {
      if (QMessageBox::question(this, QStringLiteral("Delete memory fact"),
                                QStringLiteral("Permanently delete \"%1\" and its history?")
                                    .arg(node.name),
                                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
          != QMessageBox::Yes) {
        return;
      }
      MemoryStore deleteStore(memoryDbPath(), memoryScope());
      QString error;
      if (!deleteStore.open(&error)) {
        QMessageBox::warning(this, QStringLiteral("Memory"),
                             QStringLiteral("Could not open the memory store: %1").arg(error));
        return;
      }
      // "Delete" removes the fact and its version history so closed versions
      // do not resurface under Show closed / history.
      QVector<qint64> ids;
      for (const MemoryNode &version : deleteStore.history(node.name, node.scope))
        ids.append(version.id);
      if (!ids.contains(node.id)) ids.append(node.id);
      for (qint64 id : ids) {
        if (!deleteStore.deleteNode(id, &error)) {
          QMessageBox::warning(this, QStringLiteral("Memory"),
                               QStringLiteral("Could not delete the fact: %1").arg(error));
          return;
        }
      }
      refreshMemoryPage();
      emit toastRequested(QStringLiteral("Deleted memory fact %1").arg(node.name), false);
    });
    top->addWidget(remove);
    rowLayout->addLayout(top);

    auto *dataLabel = new QLabel(node.data, row);
    dataLabel->setObjectName(QStringLiteral("memoryText"));
    dataLabel->setWordWrap(true);
    dataLabel->setTextFormat(Qt::PlainText);
    dataLabel->setStyleSheet(QStringLiteral("color:#d4d4d4;font-size:12px;"));
    rowLayout->addWidget(dataLabel);
    rowLayout->addWidget(whyLabel);

    QStringList meta;
    meta << QStringLiteral("source: %1").arg(node.source.isEmpty() ? QStringLiteral("unknown")
                                                                  : node.source);
    meta << QStringLiteral("updated %1")
                .arg(QDateTime::fromMSecsSinceEpoch(node.updated).toString(QStringLiteral("yyyy-MM-dd HH:mm")));
    if (!node.active() && node.validTo > 0) {
      meta << QStringLiteral("closed %1")
                  .arg(QDateTime::fromMSecsSinceEpoch(node.validTo).toString(QStringLiteral("yyyy-MM-dd HH:mm")));
    }
    auto *metaLabel = new QLabel(meta.join(QStringLiteral(" · ")), row);
    metaLabel->setStyleSheet(QStringLiteral("color:#8a8a8a;font-size:11px;"));
    metaLabel->setTextFormat(Qt::PlainText);
    rowLayout->addWidget(metaLabel);
    memoryListLayout_->addWidget(row);
  }
}

void SettingsDialog::setTab(const QString &tab)
{
  static const QHash<QString, int> rows{
      {QStringLiteral("general"), 0},     {QStringLiteral("appearance"), 1},
      {QStringLiteral("models"), 2},      {QStringLiteral("engines"), 2},
      {QStringLiteral("agents"), 3},      {QStringLiteral("mcp"), 4},
      {QStringLiteral("permissions"), 5}, {QStringLiteral("remote"), 6},
      {QStringLiteral("secrets"), 7},     {QStringLiteral("account"), 8},
      {QStringLiteral("about"), 9},       {QStringLiteral("skills"), 10},
      {QStringLiteral("memory"), 11}, {QStringLiteral("integrations"), 12},
      {QStringLiteral("bots"), 12}, {QStringLiteral("messaging"), 12}};
  if (nav_) {
    const int row = rows.value(tab, 0);
    nav_->setCurrentRow(row);
    if (stack_) stack_->setCurrentIndex(row);
    if (row == 6) refreshTelegramStatus(); // Remote page: service + Telegram state
    if (row == 7) refreshSecretsRows();    // Secrets page: refresh keychain state
    if (row == 3) { refreshRoles(); refreshNamedAgents(); } // Agents page
    if (row == 10) refreshSkillSuggestions(); // Skills page: pending suggestions
    if (row == 11) refreshMemoryPage();    // Memory page: reopen the SQLite store
    if (row == 12) refreshIntegrationsStatus(); // Integrations page: bot connectors
  }
}

} // namespace lazycoder

#include "settingsdialog.moc"

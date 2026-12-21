#include "ui/composer.h"

#include <memory>

#include "core/permissions.h"
#include "core/modelpresets.h"
#include "ui/icons.h"
#include "core/tokens.h"
#include "ui/widgets.h"
#include "ui/modelcatalog.h"

#include <QBuffer>
#include <QCheckBox>
#include <QDateTime>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QFileInfo>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QScreen>
#include <QImage>
#include <QImageReader>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTextBlock>
#include <QTextLayout>
#include <QTextDocument>
#include <QAbstractTextDocumentLayout>
#include <QUrl>
#include <QVBoxLayout>

namespace lazycoder {

namespace {

class ComposerInput : public QPlainTextEdit {
public:
  explicit ComposerInput(QWidget *parent = nullptr) : QPlainTextEdit(parent)
  {
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setTabChangesFocus(true);
  }

  std::function<bool(QKeyEvent *)> onKey;
  std::function<bool(const QMimeData *)> onPasteData;

protected:
  void keyPressEvent(QKeyEvent *event) override
  {
    if (onKey && onKey(event)) return;
    QPlainTextEdit::keyPressEvent(event);
  }

  // paste.js / composer.js: a large text paste becomes an attachment and an
  // image on the clipboard becomes an image attachment instead of input text.
  void insertFromMimeData(const QMimeData *source) override
  {
    if (source && onPasteData && onPasteData(source)) return;
    QPlainTextEdit::insertFromMimeData(source);
  }
};

class ModelChip : public QWidget {
public:
  explicit ModelChip(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(24);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
  }
  std::function<void()> onPressed;
  QString label = QStringLiteral("Configure a model");
  bool connected = true;

  void setLabel(const QString &text, bool isConnected)
  {
    label = text;
    connected = isConnected;
    setToolTip(label);
    updateGeometry();
    update();
  }

  bool compactIcon = false;

  void setCompact(bool compact)
  {
    if (compactIcon == compact) return;
    compactIcon = compact;
    updateGeometry();
    update();
  }

  QSize sizeHint() const override
  {
    if (compactIcon) return QSize(30, 24);
    return QSize(qMin(190, QFontMetrics(uiFont(10.5)).horizontalAdvance(label) + 34), 24);
  }

  QSize minimumSizeHint() const override
  {
    return compactIcon ? QSize(30, 24) : QSize(56, 24);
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
      painter.drawRoundedRect(rect(), 6, 6);
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(connected ? t.accent : t.textMuted);
    painter.drawEllipse(QPointF(8, height() / 2.0), 3, 3);
    if (!compactIcon && width() > 38) {
      painter.setFont(uiFont(10.5));
      painter.setPen(t.textTertiary);
      const QRectF textRect(16, 0, qMax(0, width() - 32), height());
      painter.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                       QFontMetrics(uiFont(10.5)).elidedText(label, Qt::ElideRight, int(textRect.width())));
    }
    paintIcon(painter, QStringLiteral("chevron-down"), QRectF(width() - 14, (height() - 9) / 2.0, 9, 9),
              t.textMuted);
  }

  void mousePressEvent(QMouseEvent *) override
  {
    if (onPressed) onPressed();
  }
};

// composer.js "data-act=access": shield, level label and caret. The level is
// the strongest permission currently granted.
class AccessChip : public QWidget {
public:
  explicit AccessChip(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(24);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
  }

  std::function<void()> onPressed;
  bool read = true;
  bool write = false;
  bool commands = false;

  int count() const { return (read ? 1 : 0) + (write ? 1 : 0) + (commands ? 1 : 0); }

  QString label() const
  {
    // DSH names the permission mode, not a count: the chip reads
    // "Read only" / "Workspace write" / "Full access", and Custom keeps the
    // honest "2 of 3" form because no preset describes it.
    const PermissionPreset preset = presetForAccess(read, write, commands);
    if (preset == PermissionPreset::Custom) {
      const int n = count();
      if (n == 0) return QStringLiteral("No access");
      return QStringLiteral("%1 of 3").arg(n);
    }
    return presetLabel(preset);
  }

  bool compactIcon = false;

  void setCompact(bool compact)
  {
    if (compactIcon == compact) return;
    compactIcon = compact;
    setToolTip(label());
    updateGeometry();
    update();
  }

  QSize sizeHint() const override
  {
    if (compactIcon) return QSize(28, 24);
    return QSize(QFontMetrics(uiFont(10.5, QFont::Medium)).horizontalAdvance(label()) + 38, 24);
  }

  QSize minimumSizeHint() const override
  {
    return compactIcon ? QSize(28, 24) : sizeHint();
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
      painter.drawRoundedRect(rect(), 6, 6);
    }
    // Glyph per mode, following DSH's permission glyph set: eye for read
    // only, pencil for workspace write, warning for full access, shield for
    // a custom mix.
    const PermissionPreset preset = presetForAccess(read, write, commands);
    QString icon = QStringLiteral("shield");
    QColor tint = t.textTertiary;
    if (preset == PermissionPreset::ReadOnly) {
      icon = QStringLiteral("eye");
    } else if (preset == PermissionPreset::WorkspaceWrite) {
      icon = QStringLiteral("edit");
    } else if (preset == PermissionPreset::FullAccess) {
      icon = QStringLiteral("alert");
      tint = t.danger;
    }
    paintIcon(painter, icon, QRectF(5, 6, 12, 12), tint, 1.5);
    if (!compactIcon) {
      painter.setFont(uiFont(10.5, QFont::Medium));
      painter.setPen(t.textSecondary);
      painter.drawText(QRectF(21, 0, qMax(0, width() - 34), height()), Qt::AlignVCenter | Qt::AlignLeft, label());
    }
    paintIcon(painter, QStringLiteral("chevron-down"), QRectF(width() - 12, 8, 9, 9), t.textMuted);
  }

  void mousePressEvent(QMouseEvent *) override
  {
    if (onPressed) onPressed();
  }
};

// Small floating card shared by the access and model popovers.

// One permission mode in the composer popover (DSH PermissionSelect menu):
// icon + label, a hover wash and a trailing check on the active mode.
class AccessPresetRow : public QAbstractButton {
public:
  AccessPresetRow(PermissionPreset preset, bool active, QWidget *parent = nullptr)
      : QAbstractButton(parent), preset_(preset), active_(active)
  {
    setFixedHeight(28);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setToolTip(presetDescription(preset));
    repaintOnThemeChange(this);
    connect(this, &QAbstractButton::clicked, this, [this] {
      if (onPick) onPick();
    });
  }
  std::function<void()> onPick;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (underMouse()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.bgHover);
      painter.drawRoundedRect(rect(), 6, 6);
    }
    const bool risk = preset_ == PermissionPreset::FullAccess;
    const QString icon = preset_ == PermissionPreset::ReadOnly ? QStringLiteral("eye")
        : preset_ == PermissionPreset::WorkspaceWrite                 ? QStringLiteral("edit")
                                                                     : QStringLiteral("alert");
    paintIcon(painter, icon, QRectF(6, (height() - 13) / 2.0, 13, 13),
              risk ? t.danger : (active_ ? t.primary : t.textTertiary));
    painter.setFont(uiFont(11, active_ ? QFont::DemiBold : QFont::Medium));
    painter.setPen(active_ ? t.textPrimary : t.textSecondary);
    painter.drawText(QRectF(25, 0, width() - 46, height()), Qt::AlignVCenter | Qt::AlignLeft,
                     presetLabel(preset_));
    if (active_) paintIcon(painter, QStringLiteral("check"), QRectF(width() - 19, (height() - 11) / 2.0, 11, 11),
                           t.primary);
  }

private:
  PermissionPreset preset_;
  bool active_;
};

// .composer-stat pill (speed / token usage), painted like the usage pill.
class StatPillButton : public QAbstractButton {
public:
  StatPillButton(const QString &text, bool liveDot, QWidget *parent = nullptr)
      : QAbstractButton(parent), text_(text), liveDot_(liveDot)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

  QSize sizeHint() const override
  {
    int w = QFontMetrics(uiFont(9.5)).horizontalAdvance(text_) + 14;
    if (liveDot_) w += 9;
    return QSize(w, 19);
  }

  void setText(const QString &text)
  {
    if (text_ == text) return;
    text_ = text;
    updateGeometry();
    update();
  }

  void setLiveDot(bool live)
  {
    if (liveDot_ == live) return;
    liveDot_ = live;
    updateGeometry();
    update();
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
      painter.drawRoundedRect(rect(), 9, 9);
    }
    qreal x = 6;
    if (liveDot_) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.primary);
      painter.drawEllipse(QPointF(x + 3, height() / 2.0), 2.5, 2.5);
      x += 9;
    }
    painter.setFont(uiFont(9.5));
    painter.setPen(underMouse() ? t.textPrimary : t.textMuted);
    painter.drawText(QRectF(x, 0, width() - x - 4, height()), Qt::AlignLeft | Qt::AlignVCenter, text_);
  }

private:
  QString text_;
  bool liveDot_ = false;
};

QString formatStatsDuration(qint64 ms)
{
  const qint64 value = qMax<qint64>(0, ms);
  if (value < 1000) return QStringLiteral("%1 ms").arg(value);
  const double seconds = value / 1000.0;
  if (seconds < 60) return QStringLiteral("%1 s").arg(seconds, 0, 'f', 1);
  const qint64 whole = qint64(std::round(seconds));
  return QStringLiteral("%1m %2s").arg(whole / 60).arg(whole % 60);
}

// Floating card shared by the access, model and stat popovers: elevated
// glass surface (bgElevated fill + border + soft shadow), painted here so
// every popover reads as the same frosted card instead of bare labels.
class PopoverCard : public QWidget {
public:
  explicit PopoverCard(QWidget *parent = nullptr)
      : QWidget(parent, Qt::FramelessWindowHint)
  {
    // Child of the top-level window (see SlashMenu): tool-window placement
    // is compositor-controlled on Wayland and ignores move().
    setAttribute(Qt::WA_StyledBackground, false);
    auto *shadow = new QGraphicsDropShadowEffect(this);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(0, 0, 0, 110));
    setGraphicsEffect(shadow);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.border, 1));
    painter.setBrush(t.bgElevated);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
  }
};

// Anchored detail popover (.popover-title + .usage-detail-row rows).
QWidget *showStatPopover(QWidget *anchor, const QString &title,
                         const QVector<QPair<QString, QString>> &rows)
{
  QWidget *host = static_cast<QWidget *>(anchor->window());
  if (!host || host == anchor) host = anchor;
  // PopoverCard paints the elevated glass surface; a bare translucent
  // widget here left the rows floating over the chat with no card.
  auto *pop = new PopoverCard(host);
  auto *layout = new QVBoxLayout(pop);
  layout->setContentsMargins(4, 5, 4, 5);
  layout->setSpacing(0);
  auto *titleHost = new QWidget(pop);
  auto *titleLayout = new QHBoxLayout(titleHost);
  titleLayout->setContentsMargins(9, 0, 9, 0);
  auto *titleLabel = new QLabel(title.toUpper(), titleHost);
  titleLabel->setFont(uiFont(9.5, QFont::DemiBold));
  QPalette titlePalette;
  titlePalette.setColor(QPalette::WindowText, theme().textTertiary);
  titleLabel->setPalette(titlePalette);
  titleLayout->addWidget(titleLabel);
  layout->addWidget(titleHost);
  for (const auto &row : rows) {
    auto *host = new QWidget(pop);
    auto *rowLayout = new QHBoxLayout(host);
    rowLayout->setContentsMargins(9, 4, 9, 4);
    rowLayout->setSpacing(20);
    auto *label = new QLabel(row.first, host);
    label->setFont(uiFont(11));
    QPalette labelPalette;
    labelPalette.setColor(QPalette::WindowText, theme().textSecondary);
    label->setPalette(labelPalette);
    auto *value = new QLabel(row.second, host);
    value->setFont(uiFont(11, QFont::Medium));
    QPalette valuePalette;
    valuePalette.setColor(QPalette::WindowText, theme().textPrimary);
    value->setPalette(valuePalette);
    rowLayout->addWidget(label);
    rowLayout->addStretch(1);
    rowLayout->addWidget(value);
    layout->addWidget(host);
  }
  pop->setFixedSize(qMax(214, pop->sizeHint().width()), pop->sizeHint().height());
  const QRect anchorRect = anchor->rect();
  const QPoint anchorPos = anchor->mapTo(host, anchorRect.topLeft());
  int x = qBound(0, anchorPos.x(), qMax(0, host->width() - pop->width()));
  int y = anchorPos.y() - pop->height() - 6;
  if (y < 0) y = anchorPos.y() + anchorRect.height() + 6;
  pop->move(x, y);
  pop->show();
  pop->raise();
  return pop;
}

inline QPalette paletteWithColor(const QColor &color)
{
  QPalette palette;
  palette.setColor(QPalette::Window, color);
  palette.setColor(QPalette::Base, color);
  return palette;
}


class SlashMenu : public QWidget
{
public:
  explicit SlashMenu(QWidget *parent = nullptr)
      : QWidget(parent, Qt::FramelessWindowHint)
  {
    // Child of the top-level window (reparented in updateSlashMenu), NOT a
    // Qt::Tool popup: Wayland compositors place client tool windows
    // themselves and ignore move(), which left this menu on top of the
    // composer. As a window child it positions exactly in window coords;
    // as a composer child it would clip to the card bounds instead.
    setFont(uiFont(11));
    setMouseTracking(true);
    auto *shadow = new QGraphicsDropShadowEffect(this);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(0, 0, 0, 110));
    setGraphicsEffect(shadow);
    repaintOnThemeChange(this);
  }

  struct Entry { QString command; QString description; };
  QVector<Entry> entries;
  int selected = 0;
  std::function<void(const QString &)> onChosen;

  void setEntries(QVector<Entry> next)
  {
    entries = std::move(next);
    selected = 0;
    setFixedHeight(entries.isEmpty() ? 0 : qMin(entries.size(), kMaxVisible) * 28 + 10);
    update();
  }

  static constexpr int kMaxVisible = 8;

  // First row painted: keep the selection inside the capped window.
  int firstVisible() const
  {
    if (entries.size() <= kMaxVisible) return 0;
    return qBound(0, selected - kMaxVisible + 1, entries.size() - kMaxVisible);
  }

  void moveSelection(int delta)
  {
    if (entries.isEmpty()) return;
    selected = (selected + delta + entries.size()) % entries.size();
    update();
  }

  QString currentCommand() const
  {
    return entries.isEmpty() ? QString() : entries[qBound(0, selected, entries.size() - 1)].command;
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    if (entries.isEmpty()) return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.borderTertiary, 1));
    painter.setBrush(t.bgElevated);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
    const int first = firstVisible();
    const int visible = qMin(entries.size() - first, kMaxVisible);
    // Command column sized to the widest visible command (command names
    // vary: /uncompact vs /ask), descriptions elided at the right edge.
    int commandColumn = 84;
    {
      const QFontMetrics fm(codeFont(10.5));
      for (int v = 0; v < visible; ++v) {
        commandColumn = qMax(commandColumn, fm.horizontalAdvance(entries[first + v].command) + 24);
      }
    }
    const QFontMetrics descFm(uiFont(10.5));
    for (int v = 0; v < visible; ++v) {
      const int i = first + v;
      const QRectF row(5, 5 + v * 28, width() - 10, 28);
      if (i == selected) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgHover);
        painter.drawRoundedRect(row, 5, 5);
      }
      painter.setFont(codeFont(10.5));
      painter.setPen(i == selected ? t.primary : t.textSecondary);
      painter.drawText(row.adjusted(8, 0, -180, 0), Qt::AlignVCenter | Qt::AlignLeft, entries[i].command);
      painter.setFont(uiFont(10.5));
      painter.setPen(t.textMuted);
      const QRectF descRect = row.adjusted(commandColumn, 0, -8, 0);
      painter.drawText(descRect, Qt::AlignVCenter | Qt::AlignLeft,
                       descFm.elidedText(entries[i].description, Qt::ElideRight, int(descRect.width())));
    }
    // Scroll affordances: small triangles when the list extends past the
    // visible window (keyboard/wheel scrolling otherwise looks inert).
    const auto triangle = [&painter, &t](const QPointF &center, bool up) {
      QPainterPath path;
      const qreal w = 4.5;
      const qreal h = 3.5;
      if (up) {
        path.moveTo(center.x(), center.y() - h);
        path.lineTo(center.x() + w, center.y() + h);
        path.lineTo(center.x() - w, center.y() + h);
      } else {
        path.moveTo(center.x(), center.y() + h);
        path.lineTo(center.x() + w, center.y() - h);
        path.lineTo(center.x() - w, center.y() - h);
      }
      path.closeSubpath();
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.textMuted);
      painter.drawPath(path);
    };
    if (first > 0) triangle(QPointF(width() - 12, 10), true);
    if (first + visible < entries.size()) triangle(QPointF(width() - 12, height() - 10), false);
  }

  void mouseMoveEvent(QMouseEvent *event) override
  {
    const int index = firstVisible() + int((event->position().y() - 5) / 28);
    if (index >= 0 && index < entries.size() && index != selected) {
      selected = index;
      update();
    }
  }

  void wheelEvent(QWheelEvent *event) override
  {
    // angleDelta.y()>0 is wheel-up, which moves the selection up (negative).
    const int steps = event->angleDelta().y() / 120;
    if (steps != 0) moveSelection(-steps);
    event->accept();
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    const int index = firstVisible() + int((event->position().y() - 5) / 28);
    if (index >= 0 && index < entries.size() && onChosen) onChosen(entries[index].command);
  }
};

class SendButton : public QAbstractButton {
public:
  explicit SendButton(QWidget *parent = nullptr) : QAbstractButton(parent)
  {
    setFixedSize(28, 28);
    setCursor(Qt::PointingHandCursor);
  }
  void setState(bool busy, bool canSend)
  {
    busy_ = busy;
    canSend_ = canSend;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool stop = busy_ && !canSend_;
    QColor background = stop ? t.textPrimary : t.primary;
    if (!isEnabled()) background.setAlphaF(0.38);
    if (underMouse() && isEnabled()) background = stop ? t.textSecondary : t.primaryHover;
    painter.setPen(Qt::NoPen);
    painter.setBrush(background);
    painter.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 8, 8);
    paintIcon(painter, stop ? QStringLiteral("stop") : QStringLiteral("send"),
              QRectF(7, 7, 14, 14), stop ? t.bgContainer : t.primaryFg, 1.7);
  }

  void enterEvent(QEnterEvent *) override { update(); }
  void leaveEvent(QEvent *) override { update(); }

private:
  bool busy_ = false;
  bool canSend_ = false;
};

// Decode at (near) display size instead of full resolution: building a
// 104px thumbnail from a pasted 4K screenshot used to decode ~33MB first.
// QImageReader honours setScaledSize for JPEG/PNG/WebP; formats that can't
// scale during decode simply return the full image and callers downscale.
QImage loadImageScaled(const QByteArray &data, int maxDim)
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

class AttachmentChip : public QWidget {
public:
  AttachmentChip(const QString &name, const QString &dataUrl, QWidget *parent = nullptr)
      : QWidget(parent), name_(name)
  {
    setFixedHeight(26);
    setToolTip(name);
    const int comma = int(dataUrl.indexOf(QLatin1Char(',')));
    if (dataUrl.startsWith(QStringLiteral("data:")) && comma > 0) {
      const QImage image =
          loadImageScaled(QByteArray::fromBase64(dataUrl.mid(comma + 1).toLatin1()), 48);
      if (!image.isNull()) {
        thumbnail_ = QPixmap::fromImage(image).scaled(16, 16, Qt::KeepAspectRatioByExpanding,
                                                     Qt::SmoothTransformation);
      }
    }
  }
  std::function<void()> onRemove;
  QSize sizeHint() const override
  {
    return QSize(qMin(200, QFontMetrics(uiFont(10.5)).horizontalAdvance(name_) + 40), 26);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.borderTertiary, 1));
    painter.setBrush(t.bgSubtle);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
    if (!thumbnail_.isNull()) {
      QPainterPath clip;
      clip.addRoundedRect(QRectF(6, 5, 16, 16), 4, 4);
      painter.save();
      painter.setClipPath(clip);
      painter.drawPixmap(QRectF(6, 5, 16, 16), thumbnail_, thumbnail_.rect());
      painter.restore();
    } else {
      paintIcon(painter, QStringLiteral("file"), QRectF(7, 7, 12, 12), t.textTertiary);
    }
    painter.setFont(uiFont(10.5));
    painter.setPen(t.textSecondary);
    const QRectF textRect(24, 0, width() - 44, height());
    painter.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                     QFontMetrics(uiFont(10.5)).elidedText(name_, Qt::ElideMiddle, int(textRect.width())));
    paintIcon(painter, QStringLiteral("close"), QRectF(width() - 17, 8, 9, 9), t.textMuted);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (event->position().x() > width() - 22 && onRemove) onRemove();
  }

private:
  QString name_;
  QPixmap thumbnail_;
};

// T3-style pasted-image card: a real thumbnail (not a filename pill) with
// the remove badge overlapping its top-right corner. Non-image files keep
// the AttachmentChip pill above.
class ImageAttachmentThumb : public QWidget {
public:
  ImageAttachmentThumb(const QPixmap &pixmap, const QString &name, QWidget *parent = nullptr)
      : QWidget(parent), name_(name), pixmap_(pixmap)
  {
    const qreal aspect = pixmap.height() > 0 ? qreal(pixmap.width()) / pixmap.height() : 1.0;
    thumbW_ = qBound(48, int(64 * aspect), 104);
    thumbH_ = 64;
    // Retain only a display-sized copy. Storing the full-resolution pixmap
    // kept 8-33MB per pasted screenshot alive for as long as it was attached.
    const qreal dpr = devicePixelRatioF();
    pixmap_ = pixmap.scaled(qMax(1, int(thumbW_ * dpr)), qMax(1, int(thumbH_ * dpr)),
                            Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    setFixedSize(thumbW_ + 16, thumbH_ + 16);
    setToolTip(name);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
    close_ = new IconButton(QStringLiteral("close"), 10, this);
    close_->setFixedSize(18, 18);
    close_->setRadius(9);
    close_->setActive(true);
    close_->setToolTip(QStringLiteral("Remove attachment"));
    close_->move(6 + thumbW_ - 9, 1);
    connect(close_, &QAbstractButton::clicked, this, [this] { if (onRemove) onRemove(); });
  }

  std::function<void()> onRemove;

protected:
  void enterEvent(QEnterEvent *) override { update(); }
  void leaveEvent(QEvent *) override { update(); }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    const Theme &t = theme();
    const QRectF dest(6, 10, thumbW_, thumbH_);
    // Center-crop the source to the thumb aspect, then clip rounded.
    const qreal srcAspect = pixmap_.height() > 0 ? qreal(pixmap_.width()) / pixmap_.height() : 1.0;
    const qreal dstAspect = qreal(thumbW_) / thumbH_;
    QRectF src = pixmap_.rect();
    if (srcAspect > dstAspect) {
      const qreal w = pixmap_.height() * dstAspect;
      src = QRectF((pixmap_.width() - w) / 2.0, 0, w, pixmap_.height());
    } else {
      const qreal h = pixmap_.width() / dstAspect;
      src = QRectF(0, (pixmap_.height() - h) / 2.0, pixmap_.width(), h);
    }
    QPainterPath clip;
    clip.addRoundedRect(dest, 8, 8);
    painter.save();
    painter.setClipPath(clip);
    painter.drawPixmap(dest, pixmap_, src);
    painter.restore();
    painter.setPen(QPen(underMouse() ? t.alpha(t.accent, 0.65) : t.borderTertiary, 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(dest.adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
  }

private:
  QString name_;
  QPixmap pixmap_;
  IconButton *close_ = nullptr;
  int thumbW_ = 64;
  int thumbH_ = 64;
};

// Inline attachment tokens, after T3's composer context references: an
// attachment inserts `[label](lazycoder-context://v1/<kind>/<id>)` at the
// cursor, so the prompt text itself points at the attached file/image.
struct InlineToken {
  int start = 0;
  int end = 0;
  QString label;
  QString kind;
  QString contextId;
};

QString fnv1a64Hex(const QString &value)
{
  const auto hashRun = [&value](bool reverse) {
    quint32 hash = 2166136261u;
    const int count = value.size();
    for (int i = 0; i < count; ++i) {
      const char16_t unit = value.at(reverse ? count - 1 - i : i).unicode();
      hash ^= unit;
      hash *= 16777619u;
    }
    return hash;
  };
  const auto hex8 = [](quint32 v) { return QStringLiteral("%1").arg(v, 8, 16, QLatin1Char('0')); };
  return hex8(hashRun(false)) + hex8(hashRun(true));
}

QString contextIdFor(const QString &kind, const QString &producerId)
{
  Q_UNUSED(kind);
  QString slug;
  for (const QChar ch : producerId.toLower()) {
    slug += (ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('-')) ? ch : QLatin1Char('-');
  }
  while (slug.startsWith(QLatin1Char('-'))) slug.remove(0, 1);
  while (slug.endsWith(QLatin1Char('-'))) slug.chop(1);
  slug = slug.left(24);
  return (slug.isEmpty() ? QStringLiteral("ctx") : slug) + QLatin1Char('-') + fnv1a64Hex(producerId).left(8);
}

QString sanitizeTokenLabel(const QString &label, const QString &kind)
{
  QString out;
  for (const QChar ch : label) {
    const QChar replacement = (ch == QLatin1Char('[') || ch == QLatin1Char(']') || ch == QLatin1Char('\\')
                               || ch == QLatin1Char('\r') || ch == QLatin1Char('\n'))
        ? QLatin1Char(' ')
        : ch;
    if (replacement == QLatin1Char(' ') && (out.isEmpty() || out.endsWith(QLatin1Char(' ')))) continue;
    out += replacement;
  }
  while (out.endsWith(QLatin1Char(' '))) out.chop(1);
  out = out.left(48);
  return out.isEmpty() ? kind : out;
}

QString formatInlineToken(const QString &label, const QString &kind, const QString &contextId)
{
  return QStringLiteral("[%1](lazycoder-context://v1/%2/%3)").arg(label, kind, contextId);
}

QVector<InlineToken> findInlineTokens(const QString &text)
{
  static const QRegularExpression tokenRe(
      QStringLiteral("\\[([^\\]\\n]{1,80})\\]\\(lazycoder-context://v1/(image|file)/([a-z0-9_-]+)\\)"));
  QVector<InlineToken> tokens;
  for (auto it = tokenRe.globalMatch(text); it.hasNext();) {
    const QRegularExpressionMatch match = it.next();
    tokens.append({int(match.capturedStart()), int(match.capturedEnd()),
                   match.captured(1), match.captured(2), match.captured(3)});
  }
  return tokens;
}

QString kindForRecord(const QJsonObject &record)
{
  const QString mime = record.value(QStringLiteral("mime")).toString();
  const QString dataUrl = record.value(QStringLiteral("dataUrl")).toString();
  return (mime.startsWith(QStringLiteral("image/")) || dataUrl.startsWith(QStringLiteral("data:image/")))
      ? QStringLiteral("image")
      : QStringLiteral("file");
}

// Image records become thumbnail cards; everything else keeps the pill.
QWidget *makeAttachmentWidget(const QJsonObject &record, QWidget *parent)
{
  const QString name = record.value(QStringLiteral("name")).toString();
  const QString dataUrl = record.value(QStringLiteral("dataUrl")).toString();
  const int comma = int(dataUrl.indexOf(QLatin1Char(',')));
  if (dataUrl.startsWith(QStringLiteral("data:image/")) && comma > 0) {
    const QImage image =
        loadImageScaled(QByteArray::fromBase64(dataUrl.mid(comma + 1).toLatin1()), 256);
    if (!image.isNull()) {
      return new ImageAttachmentThumb(QPixmap::fromImage(image), name, parent);
    }
  }
  return new AttachmentChip(name, dataUrl, parent);
}

} // namespace

Composer::Composer(QWidget *parent, bool compact) : QWidget(parent), compact_(compact)
{
  repaintOnThemeChange(this);
  setAttribute(Qt::WA_Hover);
  // Pre-warm the brand-icon raster cache at the picker rail/row size so
  // the first picker open does not pay the SVG decode cost (~100s of ms
  // measured cold). Static cache: later composers reuse this warm-up.
  {
    const qreal dpr = devicePixelRatioF() > 0 ? devicePixelRatioF() : 1.0;
    for (const char *brand : {"lazycoder", "claude", "opencode", "antigravity"}) {
      const QColor tint = QString::fromLatin1(brand) == QLatin1String("lazycoder")
          ? theme().textPrimary : theme().textSecondary;
      (void)brandIconPixmap(QString::fromLatin1(brand), 13, dpr, tint);
    }
  }

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(compact ? 12 : 13, compact ? 6 : 10, compact ? 10 : 13, compact ? 6 : 9);
  layout->setSpacing(4);

  attachmentHost_ = new QWidget(this);
  auto *attachmentLayout = new QGridLayout(attachmentHost_);
  attachmentLayout->setContentsMargins(0, 0, 0, 2);
  attachmentLayout->setSpacing(6);
  attachmentLayout->setColumnStretch(3, 1);
  attachmentHost_->hide();
  layout->addWidget(attachmentHost_);

  auto *slash = new SlashMenu(this);
  slash_ = slash;
  slash->hide();
  slash->onChosen = [this](const QString &command) { fillCommand(command); };
  // Floating overlay above the input (not in the layout): positioning in
  // updateSlashMenu keeps the composer card size stable while typing "/".

  auto *input = new ComposerInput(this);
  input_ = input;
  fullPlaceholder_ = QStringLiteral("Describe what you want to build, fix, or understand…  (/btw: side question)");
  input->setPlaceholderText(fullPlaceholder_);
  input->setFont(uiFont(compact ? 13 : 14));
  QPalette inputPalette = input->palette();
  inputPalette.setColor(QPalette::Base, Qt::transparent);
  inputPalette.setColor(QPalette::Text, theme().textPrimary);
  inputPalette.setColor(QPalette::PlaceholderText, theme().textMuted);
  // Pin selection colors so selected text is blue with a contrasting
  // foreground and never falls back to a charcoal/dark highlight.
  inputPalette.setColor(QPalette::Highlight, theme().selection);
  inputPalette.setColor(QPalette::HighlightedText, theme().textPrimary);
  input->setPalette(inputPalette);
  input->setMinimumHeight(compact ? 32 : 38);
  input->setMaximumHeight(210);
  layout->addWidget(input);

  // .composer-stats line: speed pill, token pill, session total.
  statsHost_ = new QWidget(this);
  statsHost_->setFixedHeight(22);
  auto *statsLayout = new QHBoxLayout(statsHost_);
  statsLayout->setContentsMargins(4, 1, 4, 2);
  statsLayout->setSpacing(4);
  statsLayout->addStretch(1);
  statsHost_->hide();
  layout->addWidget(statsHost_);

  input->onKey = [this](QKeyEvent *event) {
    // OR with the live keyboard state: some Wayland text-input paths deliver
    // Return events whose modifiers lag the physical Shift/Ctrl state.
    const Qt::KeyboardModifiers mods = event->modifiers() | QGuiApplication::keyboardModifiers();
    const bool modNow = mods & (Qt::ControlModifier | Qt::MetaModifier);
    const bool shiftNow = mods & Qt::ShiftModifier;
    auto *slash = static_cast<SlashMenu *>(slash_);
    if (slash && slash->isVisible()) {
      if (event->key() == Qt::Key_Down) { slash->moveSelection(1); return true; }
      if (event->key() == Qt::Key_Up) { slash->moveSelection(-1); return true; }
      if (event->key() == Qt::Key_Escape) { slash->hide(); return true; }
      // Plain Enter/Tab fills the command; Shift/Ctrl+Enter keeps its
      // normal meaning (newline / send) instead of replacing the text.
      if (!shiftNow && !modNow
          && (event->key() == Qt::Key_Tab || event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        fillCommand(slash->currentCommand());
        return true;
      }
    }
    if (event->key() == Qt::Key_V && (event->modifiers() & Qt::ShiftModifier)
        && (event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier))) {
      pasteAsText_ = true;
      return false;
    }
    if (event->key() != Qt::Key_Return && event->key() != Qt::Key_Enter) return false;
    const bool mod = modNow;
    const bool shift = shiftNow;
    const bool modToSend = sendKey_ == QStringLiteral("mod-enter");
    const bool shouldSend = modToSend ? mod : (!shift && !mod);
    if (shouldSend) {
      submit();
      return true;
    }
    return false;
  };

  input->onPasteData = [this](const QMimeData *data) { return addPasted(data); };
  connect(input_, &QPlainTextEdit::textChanged, this, [this] { refreshTokenSelections(); });
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] { refreshTokenSelections(); });

  connect(input->document(), &QTextDocument::contentsChanged, this, [this] {
    grow();
    updateSend();
    updateSlashMenu();
  });
  connect(input->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
          this, [this] { grow(); });

  auto *bar = new QHBoxLayout;
  bar->setContentsMargins(0, 2, 0, 0);
  bar->setSpacing(4);

  attach_ = new IconButton(QStringLiteral("paperclip"), 14, this);
  attach_->setFixedSize(26, 26);
  attach_->setToolTip(QStringLiteral("Add files"));
  connect(attach_, &QAbstractButton::clicked, this, &Composer::openAttachDialog);
  bar->addWidget(attach_, 0);

  auto *access = new AccessChip(this);
  accessChip_ = access;
  access->setObjectName(QStringLiteral("accessChip"));
  access->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  access->onPressed = [this] { showAccessPopover(); };
  bar->addWidget(access, 0);

  auto *mode = new GlassSegmentedControl(
      {QStringLiteral("Agent"), QStringLiteral("Plan"), QStringLiteral("Ask")}, 26, this);
  mode->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  modeSwitchWidget_ = mode;
  connect(mode, &GlassSegmentedControl::currentIndexChanged, this, [this](int index) {
    mode_ = index == 1 ? QStringLiteral("plan")
            : index == 2 ? QStringLiteral("ask")
                         : QStringLiteral("agent");
    emit modeChanged(mode_);
  });
  bar->addWidget(mode, 0);

  auto *model = new ModelChip(this);
  modelChip_ = model;
  model->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  model->setMaximumWidth(190);
  model->onPressed = [this] { showModelPopover(); };
  bar->addWidget(model, 1);

  bar->addStretch(1);

  setAcceptDrops(true);

  auto *send = new SendButton(this);
  send_ = send;
  connect(send, &QAbstractButton::clicked, this, [this] {
    if (!input_->toPlainText().trimmed().isEmpty() || !attachments_.isEmpty()) submit();
    else if (busy_) emit stopRequested();
  });
  bar->addWidget(send, 0);

  layout->addLayout(bar);
  grow();
  updateSend();
  updateResponsiveLayout();
}

void Composer::grow()
{
  if (!input_) return;
  const QFontMetricsF fmMin(input_->font());
  const int lineFloor = qCeil(fmMin.lineSpacing() + 2.0 * input_->document()->documentMargin());
  const int minimum = qMax(compact_ ? 30 : 34, lineFloor);
  const int viewportWidth = input_->viewport()->width();
  if (viewportWidth <= 0) {
    growWidth_ = -1;
    if (input_->height() != minimum) input_->setFixedHeight(minimum);
    return;
  }
  // Deterministic greedy wrap count: document layout heights are stale
  // before the first layout pass at a new width, which used to pin the
  // composer at its 210px maximum.
  const qreal avail = qMax(10.0, qreal(viewportWidth) - 2.0 * input_->document()->documentMargin());
  const QFontMetricsF metrics(input_->font());
  const qreal spaceWidth = metrics.horizontalAdvance(QLatin1Char(' '));
  qreal content = 0;
  int countedLines = 0;
  for (QTextBlock block = input_->document()->begin(); block.isValid(); block = block.next()) {
    const QString text = block.text();
    if (text.isEmpty()) {
      content += metrics.lineSpacing();
      ++countedLines;
      continue;
    }
    int lines = 1;
    qreal current = 0;
    for (const QString &piece : text.split(QLatin1Char(' '))) {
      QString word = piece;
      qreal wordWidth = metrics.horizontalAdvance(word);
      if (current > 0 && current + spaceWidth + wordWidth <= avail) {
        current += spaceWidth + wordWidth;
        continue;
      }
      if (current > 0) {
        ++lines;
        current = 0;
      }
      while (wordWidth > avail) {
        qreal take = 0;
        int count = 0;
        for (const QChar ch : word) {
          const qreal cw = metrics.horizontalAdvance(QString(ch));
          if (count > 0 && take + cw > avail) break;
          take += cw;
          ++count;
        }
        if (count == 0) count = 1;
        ++lines;
        word = word.mid(count);
        if (word.isEmpty()) break;
        wordWidth = metrics.horizontalAdvance(word);
      }
      current = wordWidth;
    }
    content += lines * metrics.lineSpacing();
    countedLines += lines;
  }
  // Explicit newlines always start a new visual line, but trailing empty
  // blocks do not materialize during the contentsChanged pass that reports
  // them (Shift+Enter at the end undercounts, leaving the new line clipped
  // invisible). Use the plain-text newline count as a floor.
  const int explicitLines = int(input_->toPlainText().count(QLatin1Char('\n'))) + 1;
  if (explicitLines > countedLines)
    content += (explicitLines - countedLines) * metrics.lineSpacing();
  int wanted = qBound(minimum, int(content) + int(2.0 * input_->document()->documentMargin()), 210);
  // Layout-driven height (T3-style): once the width is stable, the
  // document's own layout height is authoritative — it accounts for
  // trailing newlines and wraps the custom counter can miss. On the
  // first pass at a new width layout heights may be stale (the old
  // pin-at-max bug), so the custom count governs until the relayout
  // pass at the same width (documentSizeChanged re-runs grow()).
  const qreal docHeight = input_->document()->size().height();
  if (viewportWidth == growWidth_ && docHeight > 0)
    wanted = qMax(wanted, qBound(minimum, int(docHeight), 210));
  growWidth_ = viewportWidth;
  if (wanted == input_->height()) return;
  input_->setFixedHeight(wanted);
  input_->setVerticalScrollBarPolicy(wanted >= 210 ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
}

void Composer::updateSend()
{
  auto *send = static_cast<SendButton *>(send_);
  const bool canSend = !input_->toPlainText().trimmed().isEmpty() || !attachments_.isEmpty();
  send->setState(busy_, canSend);
  send->setToolTip(busy_ ? (canSend ? QStringLiteral("Queue message") : QStringLiteral("Stop generating"))
                        : QStringLiteral("Send"));
}

void Composer::submit()
{
  const QString raw = input_->toPlainText().trimmed();
  if (raw.isEmpty() && attachments_.isEmpty()) {
    if (busy_) emit stopRequested();
    return;
  }
  if (raw.startsWith(QLatin1Char('/'))) {
    const QString command = raw.section(QLatin1Char(' '), 0, 0);
    const QString argument = raw.section(QLatin1Char(' '), 1).trimmed();
    // /skill:<name> [text] (or /skill <name> [text]): MainWindow loads the
    // skill body — immediately with the text, or as pending context for
    // the next message when no text follows.
    QString skillName;
    QString skillArgument;
    if (command.startsWith(QStringLiteral("/skill:"))) {
      skillName = command.mid(7);
      skillArgument = argument;
    } else if (command == QStringLiteral("/skill") && !argument.isEmpty()) {
      skillName = argument.section(QLatin1Char(' '), 0, 0);
      skillArgument = argument.section(QLatin1Char(' '), 1).trimmed();
    }
    if (!skillName.isEmpty()) {
      clear();
      emit skillRequested(skillName, skillArgument);
      return;
    }
    // Local commands stay composer-local (previously handled at selection
    // time in applyCommand): /model opens this composer's picker, mode
    // commands flip this composer's mode switch like the segment buttons.
    if (command == QStringLiteral("/model")) {
      clear();
      showModelPopover();
      return;
    }
    if (command == QStringLiteral("/agent") || command == QStringLiteral("/ask")
        || command == QStringLiteral("/plan")) {
      clear();
      setMode(command.mid(1));
      return;
    }
    clear();
    emit commandRequested(command, argument);
    return;
  }
  ensureInlineTokens();
  QString content = input_->toPlainText().trimmed();
  if (!pendingSkillBody_.isEmpty()) {
    content = QStringLiteral("[Skill loaded: %1]\n\n%2\n\n---\n\n%3")
                  .arg(pendingSkillName_, pendingSkillBody_, content);
    pendingSkillName_.clear();
    pendingSkillBody_.clear();
  }
  QJsonArray files;
  for (const QJsonValue &value : attachments_) {
    const QJsonObject attachment = value.toObject();
    const QString path = attachment.value(QStringLiteral("path")).toString();
    const QString name = attachment.value(QStringLiteral("name")).toString();
    const QString mime = attachment.value(QStringLiteral("mime")).toString();
    const QString pastedText = attachment.value(QStringLiteral("text")).toString();
    if (!pastedText.isEmpty()) {
      files.append(QJsonObject{{QStringLiteral("name"), name},
                               {QStringLiteral("mime"), QStringLiteral("text/plain")},
                               {QStringLiteral("text"), pastedText}});
      content += QStringLiteral("\n\n[Attached file: %1]\n```\n%2\n```").arg(name, pastedText);
      continue;
    }
    if (mime.startsWith(QStringLiteral("image/"))) {
      files.append(QJsonObject{{QStringLiteral("name"), name},
                               {QStringLiteral("path"), path},
                               {QStringLiteral("mime"), mime},
                               {QStringLiteral("dataUrl"), attachment.value(QStringLiteral("dataUrl"))}});
      continue;
    }
    files.append(QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("path"), path}});
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
      QByteArray data = file.read(200 * 1024 + 1);
      const bool truncated = data.size() > 200 * 1024;
      if (truncated) data.resize(200 * 1024);
      if (!data.contains('\0')) {
        content += QStringLiteral("\n\n[Attached file: %1]\n```\n%2\n```").arg(name, QString::fromUtf8(data));
        if (truncated) content += QStringLiteral("\n[truncated at 200 KiB — read the rest of %1 with your file tools]").arg(path);
      } else {
        content += QStringLiteral("\n\n[Attached binary file: %1 - not included]").arg(name);
      }
    }
  }
  emit submitted(content.trimmed(), mode_, files);
  clear();
}

Composer::~Composer()
{
  hidePopovers();
  delete picker_;
  picker_ = nullptr;
  if (slash_) {
    slash_->hide();
    slash_->deleteLater();
    slash_ = nullptr;
  }
}

void Composer::clear()
{
  input_->clear();
  attachments_ = QJsonArray();
  refreshAttachments();
  hidePopovers();
  grow();
  updateSend();
}

QString Composer::text() const { return input_->toPlainText(); }

void Composer::setText(const QString &text)
{
  input_->setPlainText(text);
  input_->moveCursor(QTextCursor::End);
  grow();
  updateSend();
}

void Composer::setAttachments(const QJsonArray &attachments)
{
  attachments_ = attachments;
  refreshAttachments();
  grow();
  updateSend();
}

void Composer::focusInput()
{
  input_->setFocus(Qt::OtherFocusReason);
}

void Composer::setBusy(bool busy)
{
  busy_ = busy;
  if (modeSwitchWidget_) modeSwitchWidget_->setEnabled(!busy);
  updateSend();
  update();
}

void Composer::setPlaceholder(const QString &text)
{
  fullPlaceholder_ = text;
  refreshPlaceholder();
}

void Composer::refreshPlaceholder()
{
  if (!input_) return;
  const int w = width();
  if (w > 0 && w < 460) {
    input_->setPlaceholderText(QStringLiteral("Reply, or ask a question…"));
  } else {
    input_->setPlaceholderText(fullPlaceholder_);
  }
}

void Composer::updateResponsiveLayout()
{
  const int w = width();
  if (w <= 0) return;
  const bool compactAccess = w < 520;
  const bool compactModel = w < 350;
  if (auto *access = static_cast<AccessChip *>(accessChip_)) {
    access->setCompact(compactAccess);
  }
  if (auto *model = static_cast<ModelChip *>(modelChip_)) {
    model->setCompact(compactModel);
  }
  // Hide secondary stats pills on very narrow panes so nothing clips/overlaps.
  if (statsHost_) {
    const bool hideSpeed = w < 380;
    const bool hasAny = speedPill_ || usagePill_ || sessionStatsLabel_;
    if (speedPill_ && lastStats_.tokensPerSecond <= 0 && lastStats_.liveSpeed <= 0)
      speedPill_->hide();
    else if (speedPill_)
      speedPill_->setVisible(!hideSpeed && (lastStats_.liveSpeed > 0 || lastStats_.tokensPerSecond > 0));
    if (sessionStatsLabel_ && w < 480)
      sessionStatsLabel_->hide();
    if (usagePill_) {
      const qint64 total = qint64(lastStats_.sessionUsage.value(QStringLiteral("totalTokens")).toDouble());
      const qint64 usageTotal = (lastStats_.live && lastStats_.liveTokens > 0) ? lastStats_.liveTokens : total;
      if (usageTotal > 0) {
        if (w < 430) {
          static_cast<StatPillButton *>(usagePill_)->setText(
              QStringLiteral("%1 tok").arg(formatTokens(usageTotal)));
        } else {
          const qint64 billed = qint64(lastStats_.sessionUsage.value(QStringLiteral("inputTokens")).toDouble())
              + qint64(lastStats_.sessionUsage.value(QStringLiteral("cacheReadTokens")).toDouble())
              + qint64(lastStats_.sessionUsage.value(QStringLiteral("cacheWriteTokens")).toDouble());
          const bool hit = billed > 0;
          const int pct = hit ? int(qMin<qint64>(100, qRound(
              double(lastStats_.sessionUsage.value(QStringLiteral("cacheReadTokens")).toDouble())
              / double(billed) * 100.0))) : 0;
          static_cast<StatPillButton *>(usagePill_)->setText(
              QStringLiteral("%1 tokens%2").arg(formatTokens(usageTotal))
                  .arg(hit ? QStringLiteral(" · %1% cache").arg(pct) : QString()));
        }
      }
    }
    if (!hasAny) statsHost_->hide();
  }
  refreshPlaceholder();
}

void Composer::setMode(const QString &mode)
{
  mode_ = (mode == QStringLiteral("ask") || mode == QStringLiteral("plan")) ? mode : QStringLiteral("agent");
  if (auto *seg = static_cast<GlassSegmentedControl *>(modeSwitchWidget_)) {
    const int idx = mode_ == QStringLiteral("plan") ? 1
                    : mode_ == QStringLiteral("ask") ? 2
                                                     : 0;
    seg->setCurrentIndex(idx, true);
  }
}

void Composer::setModelLabel(const QString &label, bool connected)
{
  modelLabel_ = label;
  modelConnected_ = connected;
  refreshModelChip();
}

void Composer::refreshModelChip()
{
  if (!modelChip_) return;
  // Show the active reasoning level next to the model name ("· High"),
  // hidden while the effort is Auto.
  QString display = modelLabel_;
  if (!reasoningEffort_.isEmpty() && reasoningEffort_ != QStringLiteral("auto")) {
    QString effort = reasoningEffort_;
    effort[0] = effort[0].toUpper();
    display += QStringLiteral(" · ") + effort;
  }
  static_cast<ModelChip *>(modelChip_)->setLabel(display, modelConnected_);
}

QString Composer::addRecord(const QJsonObject &record, bool insertToken)
{
  if (attachments_.size() >= 8) return QString();
  const QString key = record.value(QStringLiteral("key")).toString();
  for (const QJsonValue &value : attachments_) {
    if (value.toObject().value(QStringLiteral("key")).toString() == key) return QString();
  }
  QJsonObject enriched = record;
  const QString kind = kindForRecord(enriched);
  // Images get short sequential labels ([image1], [image2], ...) instead
  // of the full generated filename in the prompt text.
  QString label;
  if (kind == QStringLiteral("image")) {
    int n = 1;
    for (const QJsonValue &value : attachments_) {
      if (value.toObject().value(QStringLiteral("kind")).toString() == QStringLiteral("image")) ++n;
    }
    label = QStringLiteral("image%1").arg(n);
  } else {
    label = sanitizeTokenLabel(
        enriched.value(QStringLiteral("name")).toString(QStringLiteral("file")), kind);
  }
  const QString contextId = contextIdFor(kind, key);
  enriched[QStringLiteral("contextId")] = contextId;
  enriched[QStringLiteral("kind")] = kind;
  enriched[QStringLiteral("label")] = label;
  attachments_.append(enriched);
  refreshAttachments();
  if (insertToken) insertAttachmentToken(enriched);
  return label;
}

void Composer::insertAttachmentToken(const QJsonObject &record)
{
  if (!input_) return;
  const QString token = formatInlineToken(record.value(QStringLiteral("label")).toString(),
                                          record.value(QStringLiteral("kind")).toString(),
                                          record.value(QStringLiteral("contextId")).toString());
  QTextCursor cursor = input_->textCursor();
  QString insert;
  if (cursor.position() > 0) {
    const QChar before = input_->toPlainText().at(cursor.position() - 1);
    if (before != QLatin1Char(' ') && before != QLatin1Char('\n')) insert += QLatin1Char(' ');
  }
  insert += token + QLatin1Char(' ');
  cursor.insertText(insert);
  input_->setTextCursor(cursor);
}

void Composer::removeAttachmentToken(const QString &contextId)
{
  if (!input_ || contextId.isEmpty()) return;
  QString text = input_->toPlainText();
  const QVector<InlineToken> tokens = findInlineTokens(text);
  bool changed = false;
  for (int i = tokens.size() - 1; i >= 0; --i) {
    if (tokens.at(i).contextId != contextId) continue;
    int start = tokens.at(i).start;
    int end = tokens.at(i).end;
    if (end < text.size() && text.at(end) == QLatin1Char(' ')) ++end;
    else if (start > 0 && text.at(start - 1) == QLatin1Char(' ')) --start;
    text.remove(start, end - start);
    changed = true;
  }
  if (!changed) return;
  const int caret = qMin(input_->textCursor().position(), text.size());
  input_->setPlainText(text);
  QTextCursor cursor = input_->textCursor();
  cursor.setPosition(caret);
  input_->setTextCursor(cursor);
}

void Composer::ensureInlineTokens()
{
  if (!input_) return;
  QString text = input_->toPlainText();
  QSet<QString> referenced;
  for (const InlineToken &token : findInlineTokens(text)) referenced.insert(token.contextId);
  bool appended = false;
  for (const QJsonValue &value : attachments_) {
    const QJsonObject record = value.toObject();
    const QString contextId = record.value(QStringLiteral("contextId")).toString();
    if (contextId.isEmpty() || referenced.contains(contextId)) continue;
    if (!text.isEmpty() && !text.endsWith(QLatin1Char(' ')) && !text.endsWith(QLatin1Char('\n')))
      text += QLatin1Char(' ');
    text += formatInlineToken(record.value(QStringLiteral("label")).toString(),
                              record.value(QStringLiteral("kind")).toString(), contextId)
        + QLatin1Char(' ');
    referenced.insert(contextId);
    appended = true;
  }
  if (appended) {
    const int caret = qMin(input_->textCursor().position(), text.size());
    input_->setPlainText(text);
    QTextCursor cursor = input_->textCursor();
    cursor.setPosition(caret);
    input_->setTextCursor(cursor);
  }
}

void Composer::refreshTokenSelections()
{
  if (!input_) return;
  // Per-keystroke: skip the regex scan entirely when no token can exist.
  if (!input_->toPlainText().contains(QStringLiteral("lazycoder-context://"))) {
    input_->setExtraSelections({});
    return;
  }
  const Theme &t = theme();
  QTextCharFormat format;
  format.setBackground(t.alpha(t.primary, 0.20));
  format.setForeground(t.accent);
  format.setFontWeight(QFont::DemiBold);
  QList<QTextEdit::ExtraSelection> selections;
  for (const InlineToken &token : findInlineTokens(input_->toPlainText())) {
    QTextEdit::ExtraSelection selection;
    selection.cursor = QTextCursor(input_->document());
    selection.cursor.setPosition(token.start);
    selection.cursor.setPosition(token.end, QTextCursor::KeepAnchor);
    selection.format = format;
    selections.append(selection);
  }
  input_->setExtraSelections(selections);
}

// Rebuilds the attachment row (image thumbnails + file pills, wrapping
// three per row) from attachments_. Called on every add/remove/clear.
void Composer::refreshAttachments()
{
  auto *layout = qobject_cast<QGridLayout *>(attachmentHost_->layout());
  if (!layout) return;
  while (QLayoutItem *item = layout->takeAt(0)) {
    if (QWidget *widget = item->widget()) widget->deleteLater();
    delete item;
  }
  int row = 0;
  int col = 0;
  for (const QJsonValue &value : attachments_) {
    const QJsonObject record = value.toObject();
    const QString key = record.value(QStringLiteral("key")).toString();
    QWidget *widget = makeAttachmentWidget(record, attachmentHost_);
    const QString contextId = record.value(QStringLiteral("contextId")).toString();
    const auto wireRemove = [this, key, contextId](auto *target) {
      target->onRemove = [this, key, contextId] {
        removeAttachmentToken(contextId);
        QJsonArray next;
        for (const QJsonValue &item : attachments_) {
          if (item.toObject().value(QStringLiteral("key")).toString() != key) next.append(item);
        }
        attachments_ = next;
        refreshAttachments();
      };
    };
    if (auto *chip = dynamic_cast<AttachmentChip *>(widget)) wireRemove(chip);
    else if (auto *thumb = dynamic_cast<ImageAttachmentThumb *>(widget)) wireRemove(thumb);
    if (col >= 3) {
      ++row;
      col = 0;
    }
    layout->addWidget(widget, row, col++, Qt::AlignLeft | Qt::AlignTop);
  }
  attachmentHost_->setVisible(!attachments_.isEmpty());
  updateSend();
}

void Composer::addAttachment(const QString &path)
{
  const QFileInfo info(path);
  if (!info.exists() || info.isDir()) return;
  QJsonObject record{{QStringLiteral("key"), path},
                     {QStringLiteral("name"), info.fileName()},
                     {QStringLiteral("path"), path}};
  static const QStringList imageSuffixes{QStringLiteral("png"), QStringLiteral("jpg"),
                                         QStringLiteral("jpeg"), QStringLiteral("webp"),
                                         QStringLiteral("gif"), QStringLiteral("bmp")};
  const QString suffix = info.suffix().toLower();
  if (imageSuffixes.contains(suffix)) {
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
      // Read cap+1: an oversized image must not become a silently
      // truncated (corrupt) dataUrl. Over-cap files stay path-only
      // attachments the agent can read with its tools.
      const QByteArray data = file.read(5 * 1024 * 1024 + 1);
      if (data.size() > 5 * 1024 * 1024) {
        addRecord(record);
        return;
      }
      const QString mime = suffix == QStringLiteral("png") ? QStringLiteral("image/png")
          : suffix == QStringLiteral("gif") ? QStringLiteral("image/gif")
          : suffix == QStringLiteral("webp") ? QStringLiteral("image/webp")
          : suffix == QStringLiteral("bmp") ? QStringLiteral("image/bmp")
                                            : QStringLiteral("image/jpeg");
      record[QStringLiteral("mime")] = mime;
      record[QStringLiteral("dataUrl")] = QStringLiteral("data:") + mime + QStringLiteral(";base64,")
          + QString::fromLatin1(data.toBase64());
    }
  }
  addRecord(record);
}

// composer.js onPaste: images become attachments; a plain-text paste above
// 32 KiB becomes a text file attachment so a log dump does not flood the input.
bool Composer::addPasted(const QMimeData *data)
{
  if (!data) return false;
  if (pasteAsText_) {
    pasteAsText_ = false;
    return false; // fall through to the default inline paste
  }
  const QImage image = data->hasImage() ? qvariant_cast<QImage>(data->imageData()) : QImage();
  if (!image.isNull()) {
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    addRecord(QJsonObject{{QStringLiteral("key"), QStringLiteral("paste-") + stamp},
                          {QStringLiteral("name"), QStringLiteral("pasted-image-%1.png").arg(stamp)},
                          {QStringLiteral("mime"), QStringLiteral("image/png")},
                          {QStringLiteral("dataUrl"),
                           QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64())}});
    return true;
  }
  const QString text = data->hasText() ? data->text() : QString();
  if (input_ && text.contains(QStringLiteral("lazycoder-context://"))) {
    const QVector<InlineToken> tokens = findInlineTokens(text);
    if (!tokens.isEmpty()) {
      // Copied chat text: restore the attachment records behind its inline
      // tokens (so thumbnails come back) and renumber image labels to the
      // short [imageN] form instead of the long generated filenames.
      QHash<QString, QString> labelByContext;
      int imageN = 0;
      for (const QJsonValue &value : attachments_) {
        if (value.toObject().value(QStringLiteral("kind")).toString() == QStringLiteral("image")) ++imageN;
      }
      for (const InlineToken &token : tokens) {
        if (labelByContext.contains(token.contextId)) continue;
        QString assigned = token.label;
        if (token.kind == QStringLiteral("image")) assigned = QStringLiteral("image%1").arg(++imageN);
        bool alreadyAttached = false;
        for (const QJsonValue &value : attachments_) {
          if (value.toObject().value(QStringLiteral("contextId")).toString() == token.contextId)
            alreadyAttached = true;
        }
        if (!alreadyAttached && attachmentResolver_) {
          const QJsonObject recovered = attachmentResolver_(token.kind, token.contextId);
          if (!recovered.isEmpty()) {
            if (const QString added = addRecord(recovered, false); !added.isEmpty()) assigned = added;
          }
        }
        labelByContext.insert(token.contextId, assigned);
      }
      QString rewritten = text;
      for (int i = int(tokens.size()) - 1; i >= 0; --i) {
        const InlineToken &token = tokens[i];
        rewritten.replace(token.start, token.end - token.start,
                          formatInlineToken(labelByContext.value(token.contextId), token.kind,
                                            token.contextId));
      }
      QTextCursor pasteCursor = input_->textCursor();
      pasteCursor.insertText(rewritten);
      input_->setTextCursor(pasteCursor);
      refreshTokenSelections();
      return true;
    }
  }
  if (!text.isEmpty() && text.toUtf8().size() >= 32 * 1024 && attachments_.size() < 8) {
    QString name = QStringLiteral("pasted-text.txt");
    int sequence = 2;
    const auto taken = [this](const QString &candidate) {
      for (const QJsonValue &value : attachments_) {
        if (value.toObject().value(QStringLiteral("name")).toString().compare(candidate, Qt::CaseInsensitive) == 0)
          return true;
      }
      return false;
    };
    while (taken(name)) name = QStringLiteral("pasted-text-%1.txt").arg(sequence++);
    addRecord(QJsonObject{{QStringLiteral("key"), QStringLiteral("text-") + name},
                          {QStringLiteral("name"), name},
                          {QStringLiteral("mime"), QStringLiteral("text/plain")},
                          {QStringLiteral("text"), text},
                          {QStringLiteral("size"), text.toUtf8().size()}});
    return true;
  }
  return false;
}

void Composer::addFiles(const QList<QUrl> &urls)
{
  for (const QUrl &url : urls) {
    if (!url.isLocalFile()) continue;
    addAttachment(url.toLocalFile());
  }
}

void Composer::dragEnterEvent(QDragEnterEvent *event)
{
  if (event->mimeData()->hasUrls()) {
    event->acceptProposedAction();
    return;
  }
  QWidget::dragEnterEvent(event);
}

void Composer::dropEvent(QDropEvent *event)
{
  if (!event->mimeData()->hasUrls()) {
    QWidget::dropEvent(event);
    return;
  }
  addFiles(event->mimeData()->urls());
  event->acceptProposedAction();
}

void Composer::setPermissions(bool read, bool write, bool commands)
{
  permissionRead_ = read;
  permissionWrite_ = write;
  permissionCommands_ = commands;
  updateAccessLabel();
}

void Composer::updateAccessLabel()
{
  auto *access = static_cast<AccessChip *>(accessChip_);
  if (!access) return;
  access->read = permissionRead_;
  access->write = permissionWrite_;
  access->commands = permissionCommands_;
  access->updateGeometry();
  access->update();
}

void Composer::setModelOptions(const QStringList &models)
{
  modelOptions_ = models;
}

void Composer::setModelCatalog(ModelCatalog *catalog) { catalog_ = catalog; }

void Composer::setEngineState(const QString &engine, const QString &endpointModel,
                              const QStringList &recentModels, const QString &claudeModel,
                              const QString &opencodeModel, const QString &antigravityModel,
                              bool hasClaudeKey, const QString &reasoningEffort)
{
  engineId_ = engine.isEmpty() ? QStringLiteral("local") : engine;
  endpointModel_ = endpointModel;
  recentModels_ = recentModels;
  claudeModel_ = claudeModel;
  opencodeModel_ = opencodeModel;
  antigravityModel_ = antigravityModel;
  hasClaudeKey_ = hasClaudeKey;
  reasoningEffort_ = reasoningEffort.isEmpty() ? QStringLiteral("auto") : reasoningEffort;
  if (catalog_) {
    catalog_->setEngineState(engineId_, endpointModel_, recentModels_, claudeModel_,
                             opencodeModel_, antigravityModel_, hasClaudeKey_, reasoningEffort_);
  }
  refreshModelChip();
  if (picker_) picker_->refresh();
}

QStringList effortValuesFromOptions(const QJsonArray &reasoningOptions)
{
  for (const QJsonValue &optionValue : reasoningOptions) {
    const QJsonObject option = optionValue.toObject();
    if (option.value(QStringLiteral("type")).toString() != QStringLiteral("effort")) continue;
    QStringList values;
    for (const QJsonValue &value : option.value(QStringLiteral("values")).toArray()) {
      const QString id = value.toString();
      if (!id.isEmpty() && id != QStringLiteral("auto") && !values.contains(id)) values.append(id);
    }
    return values;
  }
  return {};
}

QStringList effortValuesFromModelObject(const QJsonObject &model)
{
  QStringList values = effortValuesFromOptions(model.value(QStringLiteral("reasoning_options")).toArray());
  if (!values.isEmpty()) return values;
  for (const char *key : {"reasoning_efforts", "effort_levels", "thinking_levels", "efforts"}) {
    for (const QJsonValue &value : model.value(QLatin1String(key)).toArray()) {
      const QString id = value.toString();
      if (!id.isEmpty() && id != QStringLiteral("auto") && !values.contains(id)) values.append(id);
    }
    if (!values.isEmpty()) return values;
  }
  const QJsonObject variants = model.value(QStringLiteral("variants")).toObject();
  for (auto it = variants.constBegin(); it != variants.constEnd(); ++it) {
    if (!it.key().isEmpty() && it.key() != QStringLiteral("auto") && !values.contains(it.key())) {
      values.append(it.key());
    }
  }
  return values;
}

QHash<QString, QStringList> parseProviderEffortCatalog(const QJsonObject &catalog)
{
  QHash<QString, QStringList> result;
  // Bare-id priority: the providers whose catalogs T3-style drivers read.
  QStringList providers = {QStringLiteral("opencode"), QStringLiteral("openai"), QStringLiteral("anthropic"),
                           QStringLiteral("google"), QStringLiteral("xai"), QStringLiteral("mistral"),
                           QStringLiteral("deepseek"), QStringLiteral("qwen")};
  for (auto it = catalog.constBegin(); it != catalog.constEnd(); ++it) {
    if (!providers.contains(it.key())) providers.append(it.key());
  }
  for (const QString &provider : providers) {
    const QJsonObject models = catalog.value(provider).toObject().value(QStringLiteral("models")).toObject();
    for (auto it = models.constBegin(); it != models.constEnd(); ++it) {
      const QStringList values =
          effortValuesFromOptions(it.value().toObject().value(QStringLiteral("reasoning_options")).toArray());
      if (values.isEmpty()) continue;
      result.insert(provider + QLatin1Char('/') + it.key(), values);
      if (!result.contains(it.key())) result.insert(it.key(), values);
    }
  }
  return result;
}

void Composer::setDetectedModels(const QString &provider, const QStringList &models)
{
  detectedModels_.insert(provider, models);
  if (catalog_) catalog_->setDetectedModels(provider, models);
  if (picker_) picker_->refresh();
}

void Composer::setDetectedNote(const QString &provider, const QString &note)
{
  if (note.isEmpty())
    detectedNotes_.remove(provider);
  else
    detectedNotes_.insert(provider, note);
  if (catalog_) catalog_->setDetectedNote(provider, note);
  if (picker_) picker_->refresh();
}

void Composer::setProviderEfforts(const QHash<QString, QStringList> &efforts)
{
  providerEfforts_ = efforts;
  effortsCatalogLoaded_ = true;
  if (catalog_) catalog_->setProviderEfforts(efforts);
  if (pickerRenderReasoning_) (*pickerRenderReasoning_)();
  if (picker_) picker_->refresh();
}

void Composer::setEndpointEfforts(const QHash<QString, QStringList> &efforts)
{
  endpointEfforts_ = efforts;
  effortsCatalogLoaded_ = true;
  if (catalog_) catalog_->setEndpointEfforts(efforts);
  if (pickerRenderReasoning_) (*pickerRenderReasoning_)();
  if (picker_) picker_->refresh();
}

ModelPickerData Composer::pickerData() const
{
  if (catalog_) return catalog_->snapshot();
  ModelPickerData d;
  d.engineId = engineId_;
  d.endpointModel = endpointModel_;
  d.recentModels = recentModels_;
  d.endpointFetchedModels = endpointFetchedModels_;
  d.claudeModel = claudeModel_;
  d.opencodeModel = opencodeModel_;
  d.antigravityModel = antigravityModel_;
  d.websiteModels.reserve(houseModels().size());
  for (const HouseModel &house : houseModels()) d.websiteModels.append(house.displayName);
  d.claudeModels = claudePresetModels();
  d.endpointModels = recentModels_;
  for (const QString &model : endpointFetchedModels_) {
    if (!model.isEmpty() && !d.endpointModels.contains(model)) d.endpointModels.append(model);
  }
  d.hasClaudeKey = hasClaudeKey_;
  d.detectedModels = detectedModels_;
  d.detectedNotes = detectedNotes_;
  d.providerEfforts = providerEfforts_;
  d.endpointEfforts = endpointEfforts_;
  d.effortsCatalogLoaded = effortsCatalogLoaded_;
  d.reasoningEffort = reasoningEffort_;
  return d;
}

QStringList Composer::effortsFor(const QString &selectedKey) const
{
  const int colon = selectedKey.indexOf(QLatin1Char(':'));
  const QString engine = colon >= 0 ? selectedKey.left(colon) : QStringLiteral("endpoint");
  const QString model = colon >= 0 ? selectedKey.mid(colon + 1) : selectedKey;
  if (engine == QStringLiteral("endpoint") && endpointEfforts_.contains(model)) {
    return endpointEfforts_.value(model);
  }
  // House LazyCode models are picked by display name but catalogued
  // (models.dev / proxy) under their OpenCode upstream ids.
  QString lookupModel = model;
  if (engine == QStringLiteral("website")) {
    const QString upstream = houseUpstreamForDisplay(model);
    if (!upstream.isEmpty()) lookupModel = upstream;
  }
  if (providerEfforts_.contains(lookupModel)) return providerEfforts_.value(lookupModel);
  if (providerEfforts_.contains(model)) return providerEfforts_.value(model);
  const QString qualified = engine + QLatin1Char('/') + lookupModel;
  if (providerEfforts_.contains(qualified)) return providerEfforts_.value(qualified);
  const QString tail = lookupModel.section(QLatin1Char('/'), -1);
  if (providerEfforts_.contains(tail)) return providerEfforts_.value(tail);
  // Endpoint-reported efforts (proxy /models enrichment) keyed by the
  // upstream id — the authoritative list for house models when the
  // models.dev catalog has no entry under the display name.
  if (endpointEfforts_.contains(lookupModel)) return endpointEfforts_.value(lookupModel);
  if (endpointEfforts_.contains(tail)) return endpointEfforts_.value(tail);
  if (endpointEfforts_.contains(model)) return endpointEfforts_.value(model);
  return {};
}

void Composer::addEndpointModels(const QStringList &models)
{
  for (const QString &model : models) {
    if (!model.isEmpty() && !endpointFetchedModels_.contains(model)) {
      endpointFetchedModels_.append(model);
    }
  }
  if (catalog_) catalog_->addEndpointModels(models);
  if (picker_) picker_->refresh();
}

// composer.js updateStats: speed pill, usage pill, session total.
void Composer::updateStats(const ComposerStats &stats)
{
  if (!statsHost_) return;
  auto *layout = qobject_cast<QHBoxLayout *>(statsHost_->layout());
  if (!layout) return;
  // Pills persist across ticks (created lazily below); handlers read the
  // latest snapshot from lastStats_ instead of capturing per-tick copies.
  lastStats_ = stats;

  const QJsonObject &totals = stats.sessionUsage;
  const qint64 total = qint64(totals.value(QStringLiteral("totalTokens")).toDouble());
  const qint64 billedInput = qint64(totals.value(QStringLiteral("inputTokens")).toDouble())
      + qint64(totals.value(QStringLiteral("cacheReadTokens")).toDouble())
      + qint64(totals.value(QStringLiteral("cacheWriteTokens")).toDouble());
  const bool hasCacheHit = billedInput > 0;
  const int cacheHit = hasCacheHit
      ? int(qMin<qint64>(100, qRound(double(totals.value(QStringLiteral("cacheReadTokens")).toDouble())
                                         / double(billedInput) * 100.0)))
      : 0;
  const double speed = stats.liveSpeed > 0 ? stats.liveSpeed : stats.tokensPerSecond;
  const qint64 usageTotal = (stats.live && stats.liveTokens > 0) ? stats.liveTokens : total;

  if (!usageTotal && !stats.sessionTokens && speed <= 0) {
    if (sessionStatsLabel_) sessionStatsLabel_->setText(QString());
    statsHost_->hide();
    return;
  }
  statsHost_->show();

  if (!speedPill_) {
    speedPill_ = new StatPillButton(QString(), false, statsHost_);
    speedPill_->setToolTip(QStringLiteral("Output speed"));
    connect(speedPill_, &QAbstractButton::clicked, this, [this] {
      const ComposerStats &s = lastStats_;
      const QJsonObject &timing = s.timing;
      const double sp = s.liveSpeed > 0 ? s.liveSpeed : s.tokensPerSecond;
      QVector<QPair<QString, QString>> rows{
          {QStringLiteral("Output speed"), sp > 0 ? QStringLiteral("%1 tok/s").arg(sp, 0, 'f', 1) : QStringLiteral("n/a")},
          {QStringLiteral("Last turn"),
           timing.value(QStringLiteral("durationMs")).toDouble() > 0
               ? formatStatsDuration(qint64(timing.value(QStringLiteral("durationMs")).toDouble()))
               : QStringLiteral("n/a")},
          {QStringLiteral("First token"),
           timing.contains(QStringLiteral("ttftMs"))
               ? formatStatsDuration(qint64(timing.value(QStringLiteral("ttftMs")).toDouble()))
               : QStringLiteral("n/a")},
          {QStringLiteral("Decode time"),
           timing.value(QStringLiteral("decodeMs")).toDouble() > 0
               ? formatStatsDuration(qint64(timing.value(QStringLiteral("decodeMs")).toDouble()))
               : QStringLiteral("n/a")},
          {QStringLiteral("Output tokens"),
           formatExactTokens(qint64(s.lastUsage.value(QStringLiteral("outputTokens")).toDouble()) > 0
                                 ? qint64(s.lastUsage.value(QStringLiteral("outputTokens")).toDouble())
                                 : s.liveTokens)},
      };
      if (statPopover_) { statPopover_->deleteLater(); statPopover_ = nullptr; }
      statPopover_ = showStatPopover(speedPill_, QStringLiteral("Speed"), rows);
      trackPopover(statPopover_);
    });
    layout->addWidget(speedPill_);
  }
  speedPill_->setVisible(speed > 0);
  if (speed > 0) {
    auto *pill = static_cast<StatPillButton *>(speedPill_);
    pill->setText(QStringLiteral("%1 tok/s").arg(speed, 0, 'f', 1));
    pill->setLiveDot(stats.live);
  }
  if (!usagePill_) {
    usagePill_ = new StatPillButton(QString(), false, statsHost_);
    usagePill_->setToolTip(QStringLiteral("Token usage"));
    connect(usagePill_, &QAbstractButton::clicked, this, [this] {
      const QJsonObject &t = lastStats_.sessionUsage;
      const qint64 billed = qint64(t.value(QStringLiteral("inputTokens")).toDouble())
          + qint64(t.value(QStringLiteral("cacheReadTokens")).toDouble())
          + qint64(t.value(QStringLiteral("cacheWriteTokens")).toDouble());
      const bool hit = billed > 0;
      const int pct = hit ? int(qMin<qint64>(100, qRound(double(t.value(QStringLiteral("cacheReadTokens")).toDouble())
                                                              / double(billed) * 100.0)))
                          : 0;
      const qint64 totalNow = (lastStats_.live && lastStats_.liveTokens > 0)
          ? lastStats_.liveTokens
          : qint64(t.value(QStringLiteral("totalTokens")).toDouble());
      QVector<QPair<QString, QString>> rows{
          {QStringLiteral("Cache hit"), hit ? QStringLiteral("%1%").arg(pct) : QStringLiteral("n/a")},
          {QStringLiteral("Input"), formatExactTokens(qint64(t.value(QStringLiteral("inputTokens")).toDouble()))},
          {QStringLiteral("Cache read"), formatExactTokens(qint64(t.value(QStringLiteral("cacheReadTokens")).toDouble()))},
          {QStringLiteral("Cache write"), formatExactTokens(qint64(t.value(QStringLiteral("cacheWriteTokens")).toDouble()))},
          {QStringLiteral("Output"), formatExactTokens(qint64(t.value(QStringLiteral("outputTokens")).toDouble()))},
          {QStringLiteral("Total"), formatExactTokens(totalNow)},
      };
      if (statPopover_) { statPopover_->deleteLater(); statPopover_ = nullptr; }
      statPopover_ = showStatPopover(usagePill_, QStringLiteral("Token usage"), rows);
      trackPopover(statPopover_);
    });
    layout->addWidget(usagePill_);
  }
  usagePill_->setVisible(usageTotal > 0);
  if (usageTotal > 0) {
    static_cast<StatPillButton *>(usagePill_)->setText(QStringLiteral("%1 tokens%2")
                            .arg(formatTokens(usageTotal))
                            .arg(hasCacheHit ? QStringLiteral(" · %1% cache").arg(cacheHit) : QString()));
  }
  if (!sessionStatsLabel_) {
    sessionStatsLabel_ = new QLabel(QString(), statsHost_);
    sessionStatsLabel_->setFont(uiFont(9.5));
    QPalette palette;
    palette.setColor(QPalette::WindowText, theme().textMuted);
    sessionStatsLabel_->setPalette(palette);
    layout->addWidget(sessionStatsLabel_);
  }
  const bool showSession = stats.sessionTokens > 0 && stats.sessionTokens != usageTotal;
  sessionStatsLabel_->setVisible(showSession);
  sessionStatsLabel_->setText(showSession
                                  ? QStringLiteral("%1 this session").arg(formatTokens(stats.sessionTokens))
                                  : QString());
  updateResponsiveLayout();
}

void Composer::trackPopover(QWidget *card)
{
  if (QWidget *top = window()) top->installEventFilter(this);
  Q_UNUSED(card);
}

void Composer::hidePopovers()
{
  if (picker_) picker_->close();
  pickerRenderList_.reset();
  pickerRenderReasoning_.reset();
  pickerSearch_ = nullptr;
  // Hide synchronously (with the shadow effect detached) and explicitly
  // damage the window area the card covered: deleteLater() alone left a
  // faded ghost rectangle on Wayland — the deferred deletion never
  // repainted the exposed home/composer surface underneath.
  const auto dismiss = [this](QWidget *&slot) {
    if (!slot)
      return;
    QWidget *card = slot;
    slot = nullptr;
    const QRect geo = card->geometry();
    card->setGraphicsEffect(nullptr);
    card->hide();
    card->deleteLater();
    if (QWidget *top = window())
      top->update(geo.adjusted(-32, -32, 32, 32));
  };
  dismiss(accessPopover_);
  dismiss(modelPopover_);
  dismiss(statPopover_);
  if (QWidget *top = window()) top->removeEventFilter(this);
}

void Composer::hideSlashMenu()
{
  if (!slash_)
    return;
  const QRect geo = slash_->geometry();
  slash_->hide();
  if (QWidget *top = window())
    top->update(geo.adjusted(-32, -32, 32, 32));
}

bool Composer::eventFilter(QObject *watched, QEvent *event)
{
  QWidget *open = accessPopover_ ? accessPopover_ : statPopover_;
  if (open && watched == window()) {
    if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
      hidePopovers();
      return true;
    }
    if (event->type() == QEvent::MouseButtonPress) {
      auto *mouse = static_cast<QMouseEvent *>(event);
      if (mouse->button() != Qt::LeftButton) return false;
      const QPoint globalPress = mouse->globalPosition().toPoint();
      const QRect popRect(open->mapToGlobal(QPoint(0, 0)), open->size());
      // The chip that opened the popover toggles it itself; let its handler run.
      const bool onChip = (accessChip_ && QRect(accessChip_->mapToGlobal(QPoint(0, 0)), accessChip_->size()).contains(globalPress))
          || (modelChip_ && QRect(modelChip_->mapToGlobal(QPoint(0, 0)), modelChip_->size()).contains(globalPress));
      if (!popRect.contains(globalPress) && !onChip) hidePopovers();
    }
  }
  return QWidget::eventFilter(watched, event);
}

void Composer::showAccessPopover()
{
  if (!accessChip_) return;
  if (accessPopover_) {
    hidePopovers();
    return;
  }
  auto *card = new PopoverCard(window() ? window() : this);
  card->setObjectName(QStringLiteral("accessPopover"));
  accessPopover_ = card;
  trackPopover(card);
  card->setFixedWidth(248);
  auto *layout = new QVBoxLayout(card);
  layout->setContentsMargins(9, 9, 9, 8);
  layout->setSpacing(2);

  auto *title = new QLabel(QStringLiteral("Permission mode"), card);
  title->setFont(uiFont(10, QFont::DemiBold));
  QPalette titlePalette;
  titlePalette.setColor(QPalette::WindowText, theme().textTertiary);
  title->setPalette(titlePalette);
  layout->addWidget(title);

  // Preset rows are the primary control (DSH PermissionSelect): picking one
  // rewrites the three gates together. Full access is gated by an explicit
  // acknowledgement before it is applied.
  const PermissionPreset current =
      presetForAccess(permissionRead_, permissionWrite_, permissionCommands_);
  const auto applyPreset = [this](PermissionPreset preset) {
    const PermissionPreset now =
        presetForAccess(permissionRead_, permissionWrite_, permissionCommands_);
    if (preset == now) {
      hidePopovers();
      return;
    }
    if (presetNeedsConfirmation(preset)) {
      QMessageBox box(window() ? window() : this);
      box.setIcon(QMessageBox::Warning);
      box.setWindowTitle(QStringLiteral("Enable Full access?"));
      box.setText(QStringLiteral("Full access lets the agent read, edit and run commands "
                                 "without stopping for confirmation."));
      box.setInformativeText(QStringLiteral("Only use it when you trust the current task."));
      auto *ack = new QCheckBox(QStringLiteral("I understand the risks and want to continue"), &box);
      box.setCheckBox(ack);
      box.setStandardButtons(QMessageBox::Cancel | QMessageBox::Ok);
      if (QAbstractButton *ok = box.button(QMessageBox::Ok)) {
        ok->setText(QStringLiteral("Enable Full access"));
        ok->setEnabled(false);
        QObject::connect(ack, &QCheckBox::toggled, ok, &QWidget::setEnabled);
      }
      if (box.exec() != QMessageBox::Ok) return;
    }
    const PermissionAccess access = accessForPreset(preset);
    permissionRead_ = access.read;
    permissionWrite_ = access.write;
    permissionCommands_ = access.commands;
    updateAccessLabel();
    emit permissionsChanged(permissionRead_, permissionWrite_, permissionCommands_);
    hidePopovers();
  };
  for (PermissionPreset preset : selectablePresets()) {
    auto *row = new AccessPresetRow(preset, preset == current, card);
    row->setObjectName(QStringLiteral("accessPreset_") + presetId(preset));
    row->onPick = [applyPreset, preset] { applyPreset(preset); };
    layout->addWidget(row);
  }
  if (current == PermissionPreset::Custom) {
    auto *custom = new QLabel(
        QStringLiteral("Custom mix · %1 of 3 gates granted").arg(
            int(permissionRead_) + int(permissionWrite_) + int(permissionCommands_)),
        card);
    custom->setFont(uiFont(9.5));
    custom->setContentsMargins(25, 0, 0, 2);
    QPalette customPalette;
    customPalette.setColor(QPalette::WindowText, theme().textMuted);
    custom->setPalette(customPalette);
    layout->addWidget(custom);
  }

  auto *fineHead = new QLabel(QStringLiteral("Fine-grained"), card);
  fineHead->setFont(uiFont(10, QFont::DemiBold));
  fineHead->setContentsMargins(0, 7, 0, 2);
  QPalette finePalette;
  finePalette.setColor(QPalette::WindowText, theme().textTertiary);
  fineHead->setPalette(finePalette);
  layout->addWidget(fineHead);

  const auto row = [&](const QString &label, const QString &hintText, bool checked,
                       std::function<void(bool)> changed) {
    auto *widget = new QWidget(card);
    auto *widgetLayout = new QHBoxLayout(widget);
    widgetLayout->setContentsMargins(2, 3, 2, 3);
    widgetLayout->setSpacing(8);
    auto *copy = new QWidget(widget);
    auto *copyLayout = new QVBoxLayout(copy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(0);
    auto *name = new QLabel(label, copy);
    name->setFont(uiFont(11, QFont::DemiBold));
    QPalette namePalette;
    namePalette.setColor(QPalette::WindowText, theme().textPrimary);
    name->setPalette(namePalette);
    auto *detail = new QLabel(hintText, copy);
    detail->setFont(uiFont(9.5));
    QPalette detailPalette;
    detailPalette.setColor(QPalette::WindowText, theme().textMuted);
    detail->setPalette(detailPalette);
    copyLayout->addWidget(name);
    copyLayout->addWidget(detail);
    auto *box = new QCheckBox(widget);
    box->setChecked(checked);
    QObject::connect(box, &QCheckBox::toggled, card, [changed](bool value) { changed(value); });
    widgetLayout->addWidget(copy, 1);
    widgetLayout->addWidget(box);
    layout->addWidget(widget);
  };
  row(QStringLiteral("Read project files"), QStringLiteral("List and read files for context"),
      permissionRead_, [this](bool value) {
        permissionRead_ = value;
        updateAccessLabel();
        emit permissionsChanged(permissionRead_, permissionWrite_, permissionCommands_);
      });
  row(QStringLiteral("Edit files"), QStringLiteral("Create and modify files, with diffs"),
      permissionWrite_, [this](bool value) {
        permissionWrite_ = value;
        updateAccessLabel();
        emit permissionsChanged(permissionRead_, permissionWrite_, permissionCommands_);
      });
  row(QStringLiteral("Run commands"), QStringLiteral("Execute shell commands in the project"),
      permissionCommands_, [this](bool value) {
        permissionCommands_ = value;
        updateAccessLabel();
        emit permissionsChanged(permissionRead_, permissionWrite_, permissionCommands_);
      });

  auto *separator = new QWidget(card);
  separator->setFixedHeight(1);
  separator->setAutoFillBackground(true);
  QPalette linePalette = separator->palette();
  linePalette.setColor(QPalette::Window, theme().borderTertiary);
  separator->setPalette(linePalette);
  layout->addWidget(separator);

  auto *manage = new QPushButton(QStringLiteral("All settings…"), card);
  manage->setFlat(true);
  manage->setCursor(Qt::PointingHandCursor);
  manage->setFont(uiFont(11));
  connect(manage, &QPushButton::clicked, this, [this] {
    if (accessPopover_) { accessPopover_->deleteLater(); accessPopover_ = nullptr; }
    emit settingsRequested();
  });
  layout->addWidget(manage);

  card->adjustSize();
  QWidget *host = window() ? window() : this;
  const QPoint anchor = accessChip_->mapTo(host, QPoint(0, 0));
  const int x = qBound(4, anchor.x(), qMax(4, host->width() - card->width() - 4));
  int y = anchor.y() - card->height() - 6;
  if (y < 4) y = anchor.y() + accessChip_->height() + 6;
  card->move(x, y);
  card->show();
  card->raise();
}

// composer.js openModel: recent models for this endpoint plus a reasoning
// level. Choosing a row switches the model for the next request.
namespace {

// .mp-row / .mp-level painted row button (hover + active washes).
class PickerRowButton : public QAbstractButton {
public:
  explicit PickerRowButton(QWidget *parent = nullptr) : QAbstractButton(parent)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

  bool activeRow = false;

protected:
  void paintEvent(QPaintEvent *) override
  {
    const Theme &t = theme();
    if (activeRow) {
      QPainter painter(this);
      painter.setRenderHint(QPainter::Antialiasing, true);
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.dark ? t.fillSecondary : t.bgActive);
      painter.drawRoundedRect(rect(), 6, 6);
    } else if (underMouse() && isEnabled()) {
      QPainter painter(this);
      painter.setRenderHint(QPainter::Antialiasing, true);
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.bgHover);
      painter.drawRoundedRect(rect(), 6, 6);
    }
  }
};

QLabel *pickerLabel(const QString &text, double size, const QColor &color, QWidget *parent,
                    QFont::Weight weight = QFont::Normal)
{
  auto *label = new QLabel(text, parent);
  label->setFont(uiFont(size, weight));
  QPalette palette;
  palette.setColor(QPalette::WindowText, color);
  label->setPalette(palette);
  return label;
}

} // namespace

// composer.js openModel: provider rail + searchable grouped models +
// reasoning side panel + settings footer.
void Composer::showModelPopover()
{
  if (!modelChip_) return;
  if (!picker_) {
    if (catalog_) {
      ModelPickerOptions chat;
      chat.shortcuts = true;
      chat.compact = false;
      chat.autoPosition = true;
      chat.showComposerFooterText = true;
      chat.showReasoningHelp = true;
      picker_ = createModelPicker(modelChip_, catalog_, chat);
    } else {
      picker_ = new ModelPicker(window() ? window() : this);
      picker_->setDataSource([this] { return pickerData(); });
      picker_->setOptions(ModelPickerOptions{});
    }
    picker_->onModelSelected = [this](const QString &provider, const QString &model) {
      pickerSelected_ = provider + QLatin1Char(':') + model;
      emit providerModelSelected(provider, model);
      refreshModelChip();
    };
    picker_->onReasoningChanged = [this](const QString &level) {
      reasoningEffort_ = level;
      if (catalog_) catalog_->setReasoningEffort(level);
      emit reasoningChanged(level);
      refreshModelChip();
    };
    picker_->onModelSettingsRequested = [this] {
      hidePopovers();
      emit modelSettingsRequested();
    };
    picker_->onPickerOpened = [this] { emit modelPickerOpened(); };
  }
  if (picker_->isOpen())
    picker_->close();
  else
    picker_->open(modelChip_);
}
void ModelPicker::open(QWidget *anchor)
{
  if (!anchor) return;
  anchor_ = anchor;
  syncData();
  shortcutsEnabled_ = options_.shortcuts;
  pickerFilter_ = QStringLiteral("all");
  if (card_) {
    card_->hide();
    card_->deleteLater();
    card_ = nullptr;
  }
  if (onPickerOpened) onPickerOpened();
  auto *card = new PopoverCard(window() ? window() : this);
  card_ = card;
  if (QWidget *top = window()) top->installEventFilter(this);
  card->setFixedWidth(520);
  auto *root = new QVBoxLayout(card);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);

  auto *bodyRow = new QWidget(card);
  auto *bodyLayout = new QHBoxLayout(bodyRow);
  bodyLayout->setContentsMargins(0, 0, 0, 0);
  bodyLayout->setSpacing(0);
  root->addWidget(bodyRow);

  // Provider rail.
  auto *rail = new QWidget(bodyRow);
  rail->setFixedWidth(38);
  auto *railLayout = new QVBoxLayout(rail);
  railLayout->setContentsMargins(0, 8, 0, 8);
  railLayout->setSpacing(2);
  railLayout->addStretch(1);
  struct RailEntry { QString id; QString icon; QString label; };
  const QVector<RailEntry> railEntries{
      {QStringLiteral("all"), QStringLiteral("grid"), QStringLiteral("All providers")},
      {QStringLiteral("endpoint"), QStringLiteral("code"), QStringLiteral("Custom Endpoint")},
      {QStringLiteral("claude"), QStringLiteral("claude"), QStringLiteral("Claude Agent")},
      {QStringLiteral("opencode"), QStringLiteral("opencode"), QStringLiteral("OpenCode")},
      {QStringLiteral("antigravity"), QStringLiteral("antigravity"), QStringLiteral("Antigravity")},
  };
  QHash<QString, IconButton *> railButtons;
  for (const auto &entry : railEntries) {
    auto *button = new IconButton(entry.icon, 13, rail);
    if (entry.icon == QStringLiteral("claude") || entry.icon == QStringLiteral("opencode")
        || entry.icon == QStringLiteral("antigravity")) {
      button->setCustomPixmap(
          brandIconPixmap(entry.icon, 13, devicePixelRatioF(), theme().textSecondary));
    }
    button->setFixedSize(26, 26);
    button->setRadius(13);
    button->setToolTip(entry.label);
    button->setActive(entry.id == QStringLiteral("all"));
    railButtons.insert(entry.id, button);
    railLayout->addWidget(button, 0, Qt::AlignHCenter);
  }
  railLayout->addStretch(1);
  bodyLayout->addWidget(rail);

  // Main column: search + list.
  auto *mainCol = new QWidget(bodyRow);
  auto *mainLayout = new QVBoxLayout(mainCol);
  mainLayout->setContentsMargins(0, 0, 0, 0);
  mainLayout->setSpacing(0);
  auto *searchRow = new QWidget(mainCol);
  auto *searchLayout = new QHBoxLayout(searchRow);
  searchLayout->setContentsMargins(10, 8, 10, 8);
  searchLayout->setSpacing(6);
  auto *searchIcon = new QLabel(searchRow);
  searchIcon->setPixmap(iconPixmap(QStringLiteral("search"), 12, theme().textTertiary, devicePixelRatioF()));
  searchLayout->addWidget(searchIcon);
  auto *search = new QLineEdit(searchRow);
  pickerSearch_ = search;
  search->setFrame(false);
  search->setFont(uiFont(12));
  search->setPlaceholderText(QStringLiteral("Search models..."));
  search->installEventFilter(this);
  {
    QPalette searchPalette = search->palette();
    searchPalette.setColor(QPalette::Base, Qt::transparent);
    searchPalette.setColor(QPalette::Text, theme().textPrimary);
    searchPalette.setColor(QPalette::PlaceholderText, theme().textMuted);
    searchPalette.setColor(QPalette::Highlight, theme().selection);
    searchPalette.setColor(QPalette::HighlightedText, theme().textPrimary);
    search->setPalette(searchPalette);
  }
  searchLayout->addWidget(search, 1);
  mainLayout->addWidget(searchRow);
  auto *searchDivider = new QFrame(mainCol);
  searchDivider->setFrameShape(QFrame::HLine);
  searchDivider->setFixedHeight(1);
  searchDivider->setAutoFillBackground(true);
  searchDivider->setPalette(paletteWithColor(QColor(0x2e, 0x2e, 0x2e)));
  mainLayout->addWidget(searchDivider);

  auto *listScroll = new QScrollArea(mainCol);
  listScroll->setFrameShape(QFrame::NoFrame);
  listScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  listScroll->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  listScroll->setWidgetResizable(true);
  listScroll->setMaximumHeight(300);
  listScroll->setBackgroundRole(QPalette::Window);
  auto *listHost = new QWidget;
  auto *listLayout = new QVBoxLayout(listHost);
  listLayout->setContentsMargins(4, 4, 4, 4);
  listLayout->setSpacing(1);
  listLayout->addStretch(1);
  listScroll->setWidget(listHost);
  mainLayout->addWidget(listScroll);
  bodyLayout->addWidget(mainCol, 1);

  // Reasoning side.
  auto *side = new QWidget(bodyRow);
  side->setFixedWidth(195);
  auto *sideLayout = new QVBoxLayout(side);
  sideLayout->setContentsMargins(10, 10, 10, 10);
  sideLayout->setSpacing(6);
  auto *sideTitle = pickerLabel(QStringLiteral("REASONING"), 10, theme().textTertiary, side, QFont::DemiBold);
  auto *sideModel = pickerLabel(QString(), 11, theme().textPrimary, side, QFont::Medium);
  sideModel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  sideLayout->addWidget(sideTitle);
  sideLayout->addWidget(sideModel);
  auto *levelsHost = new QWidget(side);
  auto *levelsLayout = new QVBoxLayout(levelsHost);
  levelsLayout->setContentsMargins(0, 0, 0, 0);
  levelsLayout->setSpacing(2);
  sideLayout->addWidget(levelsHost);
  sideLayout->addStretch(1);
  if (options_.showReasoningHelp) {
    auto *sideHint = new QLabel(
        QStringLiteral("Sent as <span style='font-family:monospace'>reasoning_effort</span> when the model supports it."),
        side);
    sideHint->setFont(uiFont(10));
    sideHint->setWordWrap(true);
    {
      QPalette hintPalette;
      hintPalette.setColor(QPalette::WindowText, theme().textMuted);
      sideHint->setPalette(hintPalette);
    }
    sideLayout->addWidget(sideHint);
    auto *sideNoteLine = new QFrame(side);
    sideNoteLine->setFrameShape(QFrame::HLine);
    sideNoteLine->setFixedHeight(1);
    sideNoteLine->setAutoFillBackground(true);
    sideNoteLine->setPalette(paletteWithColor(QColor(0x2e, 0x2e, 0x2e)));
    sideLayout->addWidget(sideNoteLine);
    auto *sideNote = pickerLabel(
        QStringLiteral("Endpoint, Claude Agent, OpenCode and Antigravity are all available as agent engines."),
        9.5, theme().textMuted, side);
    sideNote->setWordWrap(true);
    sideLayout->addWidget(sideNote);
  }
  bodyLayout->addWidget(side);

  // Footer.
  auto *foot = new QWidget(card);
  auto *footLayout = new QHBoxLayout(foot);
  footLayout->setContentsMargins(8, 6, 8, 6);
  footLayout->setSpacing(10);
  auto *footDivider = new QFrame(card);
  footDivider->setFrameShape(QFrame::HLine);
  footDivider->setFixedHeight(1);
  footDivider->setAutoFillBackground(true);
  footDivider->setPalette(paletteWithColor(QColor(0x2e, 0x2e, 0x2e)));
  root->addWidget(footDivider);
  if (options_.showComposerFooterText) {
    auto *accessHost = new QWidget(foot);
    auto *accessLayout = new QHBoxLayout(accessHost);
    accessLayout->setContentsMargins(0, 0, 0, 0);
    accessLayout->setSpacing(5);
    auto *shield = new QLabel(accessHost);
    shield->setPixmap(iconPixmap(QStringLiteral("shield"), 11, theme().textTertiary, devicePixelRatioF()));
    accessLayout->addWidget(shield);
    accessLayout->addWidget(pickerLabel(QStringLiteral("Access from the composer"), 10, theme().textTertiary, accessHost));
    footLayout->addWidget(accessHost);
  }
  footLayout->addStretch(1);
  auto *manage = new QPushButton(foot);
  manage->setFlat(true);
  manage->setCursor(Qt::PointingHandCursor);
  manage->setFixedHeight(24);
  manage->setMinimumHeight(24);
  manage->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  auto *manageLayout = new QHBoxLayout(manage);
  manageLayout->setContentsMargins(7, 0, 7, 0);
  manageLayout->setSpacing(5);
  auto *manageIcon = new QLabel(manage);
  manageIcon->setPixmap(iconPixmap(QStringLiteral("sliders"), 12, theme().textTertiary, devicePixelRatioF()));
  manageLayout->addWidget(manageIcon);
  manageLayout->addWidget(pickerLabel(QStringLiteral("Model settings"), 10.5, theme().textTertiary, manage));
  manage->setMinimumWidth(qMax(manage->sizeHint().width(), 150));
  connect(manage, &QPushButton::clicked, this, [this] {
    close();
    if (onModelSettingsRequested) onModelSettingsRequested();
  });
  footLayout->addWidget(manage);
  root->addWidget(foot);
  root->addWidget(bodyRow);
  // Move the foot below the body row (it was appended after bodyRow logically
  // by construction order; enforce visual order).
  root->removeWidget(foot);
  root->removeWidget(footDivider);
  root->addWidget(footDivider);
  root->addWidget(foot);

  pickerSelected_ = currentKey();
  pickerFilter_ = QStringLiteral("all");

  struct Group {
    QString id;
    QString label;
    QString note;
    QStringList models;
  };
  const auto buildGroups = [this] {
    QVector<Group> groups;
    // No hardcoded endpoint presets: this section shows only the user's
    // configured model, recently used models, and models fetched from
    // (or added for) their own endpoint.
    // House LazyCode models: unlimited, executed through the OpenCode
    // engine loop (official client), listed ahead of the fold.
    groups.append({QStringLiteral("website"), QStringLiteral("LazyCode Models"), QStringLiteral("Unlimited"),
                   websiteModels_});
    groups.append({QStringLiteral("endpoint"), QStringLiteral("Custom Endpoint"), QString(), endpointModels_});
    groups.append({QStringLiteral("claude"),
                   QStringLiteral("Claude Agent") + (hasClaudeKey_ ? QString() : QStringLiteral(" · key required")),
                   QString(),
                   claudeModels_});
    const QStringList opencodeModels = detectedModels_.value(QStringLiteral("opencode"));
    groups.append({QStringLiteral("opencode"), QStringLiteral("OpenCode"),
                   opencodeModels.isEmpty() ? detectedNotes_.value(QStringLiteral("opencode")) : QString(),
                   opencodeModels});
    const QStringList antigravityModels = detectedModels_.value(QStringLiteral("antigravity"));
    // The fetcher reports why the list is empty (missing CLI, signed out,
    // ...); fall back to the not-detected text for catalogs that never set
    // a note, so the group never renders as a bare "No matching models".
    QString antigravityNote = detectedNotes_.value(QStringLiteral("antigravity"));
    if (antigravityModels.isEmpty() && antigravityNote.isEmpty())
      antigravityNote = QStringLiteral("The Antigravity CLI was not detected on this machine.");
    groups.append({QStringLiteral("antigravity"), QStringLiteral("Antigravity"),
                   antigravityModels.isEmpty() ? antigravityNote : QString(), antigravityModels});
    return groups;
  };

  // Shared holders: model rows re-render the list and the reasoning pane,
  // and reasoning buttons re-render themselves, so both std::functions must
  // exist before either is defined.
  auto renderList = std::make_shared<std::function<void()>>();
  auto renderReasoning = std::make_shared<std::function<void()>>();
  // Weak self/mutual captures: shared copies here formed a reference
  // cycle (function -> itself) that leaked every popover's closures.
  *renderList = [this, listLayout, listHost, search, buildGroups,
                 renderListW = std::weak_ptr<std::function<void()>>(renderList),
                 renderReasoningW = std::weak_ptr<std::function<void()>>(renderReasoning)]() mutable {
    auto renderList = renderListW.lock();
    auto renderReasoning = renderReasoningW.lock();
    if (!renderList || !renderReasoning)
      return;
    // Bulk rebuild: with up to ~300 model rows, per-insert layout
    // activation + painting dominated picker-open time. Disable the
    // layout and painting for the whole rebuild; re-enabling the layout
    // performs a single activation (and shows the new rows).
    listHost->setUpdatesEnabled(false);
    listLayout->setEnabled(false);
    while (listLayout->count() > 1) {
      QLayoutItem *item = listLayout->takeAt(0);
      if (QWidget *widget = item->widget()) widget->deleteLater();
      delete item;
    }
    pickerRows_.clear();
    const QString term = search->text().trimmed().toLower();
    const QString current = currentKey();
    auto groups = buildGroups();
    if (!current.isEmpty()) {
      // Always keep the current row reachable: a saved role model that the
      // catalog has not refreshed yet still gets a row and the "current" mark.
      const int sep = current.indexOf(QLatin1Char(':'));
      const QString gid = sep >= 0 ? current.left(sep) : QStringLiteral("endpoint");
      const QString model = sep >= 0 ? current.mid(sep + 1) : current;
      bool found = false;
      for (const Group &g : groups) {
        if (g.id == gid && g.models.contains(model)) { found = true; break; }
      }
      if (!found) {
        Group *target = nullptr;
        for (Group &g : groups) {
          if (g.id == gid) { target = &g; break; }
        }
        if (!target) {
          for (Group &g : groups) {
            if (g.id == QStringLiteral("endpoint")) { target = &g; break; }
          }
        }
        if (target) target->models.append(model);
      }
    }
    const QString &selected = pickerSelected_;
    const QString chosen = selected.contains(QLatin1Char(':')) ? selected : QStringLiteral("endpoint:") + selected;
    int index = 0;
    bool anyVisible = false;
    for (const Group &group : groups) {
      if (pickerFilter_ != QStringLiteral("all") && group.id != pickerFilter_) continue;
      QStringList visible;
      for (const QString &model : group.models) {
        if (term.isEmpty() || (group.id + QLatin1Char(':') + model).toLower().contains(term)
            || model.toLower().contains(term)) {
          visible.append(model);
        }
      }
      if (visible.isEmpty()) {
        if (!group.note.isEmpty()) {
          auto *host = new QWidget(listHost);
          auto *hostLayout = new QVBoxLayout(host);
          hostLayout->setContentsMargins(8, 4, 8, 3);
          hostLayout->addWidget(pickerLabel(group.label.toUpper(), 9.5, theme().textMuted, host, QFont::DemiBold));
          auto *note = pickerLabel(group.note, 10.5, theme().textTertiary, host);
          note->setWordWrap(true);
          hostLayout->addWidget(note);
          listLayout->insertWidget(listLayout->count() - 1, host);
          anyVisible = true;
        }
        if (group.id == QStringLiteral("endpoint") && term.isEmpty()) {
          // Nothing user-added/recent/fetched yet: offer to add an endpoint
          // instead of showing a bare header (or any default model).
          auto *groupLabel =
              pickerLabel(group.label.toUpper(), 9.5, theme().textMuted, listHost, QFont::DemiBold);
          groupLabel->setContentsMargins(8, 4, 8, 3);
          listLayout->insertWidget(listLayout->count() - 1, groupLabel);
          auto *addBtn = new PickerRowButton(listHost);
          addBtn->setFixedHeight(30);
          auto *addLayout = new QHBoxLayout(addBtn);
          addLayout->setContentsMargins(8, 0, 8, 0);
          addLayout->setSpacing(8);
          auto *plusIcon = new QLabel(addBtn);
          plusIcon->setPixmap(
              iconPixmap(QStringLiteral("plus"), 13, theme().accent, devicePixelRatioF()));
          addLayout->addWidget(plusIcon);
          addLayout->addWidget(pickerLabel(QStringLiteral("Add Endpoint"), 12, theme().accent, addBtn));
          addLayout->addStretch(1);
          connect(addBtn, &QAbstractButton::clicked, this, [this] {
            close();
            if (onModelSettingsRequested) onModelSettingsRequested();
          });
          listLayout->insertWidget(listLayout->count() - 1, addBtn);
          anyVisible = true;
        }
        continue;
      }
      anyVisible = true;
      auto *groupLabel = pickerLabel(group.label.toUpper(), 9.5, theme().textMuted, listHost, QFont::DemiBold);
      groupLabel->setContentsMargins(8, 4, 8, 3);
      listLayout->insertWidget(listLayout->count() - 1, groupLabel);
      for (const QString &model : visible) {
        const QString key = group.id + QLatin1Char(':') + model;
        auto *row = new PickerRowButton(listHost);
        row->setFixedHeight(30);
        row->activeRow = key == chosen;
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(8, 0, 8, 0);
        rowLayout->setSpacing(8);
        QString iconName = QStringLiteral("code");
        if (group.id == QStringLiteral("claude")) iconName = QStringLiteral("claude");
        else if (group.id == QStringLiteral("opencode")) iconName = QStringLiteral("opencode");
        else if (group.id == QStringLiteral("antigravity")) iconName = QStringLiteral("antigravity");
        else if (model.contains(QStringLiteral("claude"), Qt::CaseInsensitive)) iconName = QStringLiteral("claude");
        else if (model.contains(QStringLiteral("gpt"), Qt::CaseInsensitive)
                 || model.contains(QStringLiteral("reason"), Qt::CaseInsensitive)
                 || (model.size() >= 2 && (model.at(0) == QLatin1Char('o') || model.at(0) == QLatin1Char('O'))
                     && model.at(1) >= QLatin1Char('1') && model.at(1) <= QLatin1Char('9'))) iconName = QStringLiteral("openai");
        auto *icon = new QLabel(row);
        if (group.id == QStringLiteral("website")) {
          icon->setPixmap(brandIconPixmap(QStringLiteral("lazycoder"), 13, devicePixelRatioF(),
                                          theme().textPrimary));
        } else if (iconName == QStringLiteral("claude") || iconName == QStringLiteral("opencode")
                   || iconName == QStringLiteral("antigravity")) {
          icon->setPixmap(brandIconPixmap(iconName, 13, devicePixelRatioF(), theme().textSecondary));
        } else {
          icon->setPixmap(iconPixmap(iconName, 13, theme().textTertiary, devicePixelRatioF()));
        }
        rowLayout->addWidget(icon);
        const bool house = group.id == QStringLiteral("website");
        auto *name = pickerLabel(model, 12,
                                 key == chosen ? theme().textPrimary : theme().textSecondary, row);
        name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        rowLayout->addWidget(name, 1);
        if (key == current) {
          rowLayout->addWidget(pickerLabel(QStringLiteral("current"), 9, theme().accent, row, QFont::Bold));
        }
        if (house) {
          rowLayout->addWidget(pickerLabel(QStringLiteral("∞"), 12, theme().accent, row, QFont::Bold));
        }
        if (index < 9) {
          rowLayout->addWidget(pickerLabel(QStringLiteral("Ctrl+%1").arg(index + 1), 9.5, theme().textMuted, row));
        }
        ++index;
        pickerRows_.append({group.id, model});
        connect(row, &QAbstractButton::clicked, this, [this, group, model, renderList, renderReasoning] {
          // Stay open: the reasoning effort pane beside the list is the
          // next choice (T3's picker works the same way). Selecting an
          // effort, Esc, or clicking away closes it.
          pickerSelected_ = group.id + QLatin1Char(':') + model;
          if (onModelSelected) onModelSelected(group.id, model);
          if (reasoningEffort_ != QStringLiteral("auto") && effortsCatalogLoaded_
              && !effortsFor(pickerSelected_).contains(reasoningEffort_)) {
            reasoningEffort_ = QStringLiteral("auto");
            if (onReasoningChanged) onReasoningChanged(reasoningEffort_);
          }
          (*renderList)();
          (*renderReasoning)();
        });
        listLayout->insertWidget(listLayout->count() - 1, row);
      }
    }
    if (!anyVisible) {
      auto *empty = pickerLabel(QStringLiteral("No matching models"), 11, theme().textTertiary, listHost);
      empty->setAlignment(Qt::AlignCenter);
      listLayout->insertWidget(listLayout->count() - 1, empty);
    }
    listLayout->setEnabled(true);
    listHost->setUpdatesEnabled(true);
  };

  *renderReasoning = [this, levelsLayout, levelsHost, sideModel,
                      renderReasoningW = std::weak_ptr<std::function<void()>>(renderReasoning)]() mutable {
    auto renderReasoning = renderReasoningW.lock();
    if (!renderReasoning)
      return;
    const QString &selected = pickerSelected_;
    sideModel->setText(selected.mid(selected.indexOf(QLatin1Char(':')) + 1));
    levelsHost->setUpdatesEnabled(false);
    levelsLayout->setEnabled(false);
    while (levelsLayout->count() > 0) {
      QLayoutItem *item = levelsLayout->takeAt(0);
      if (QWidget *widget = item->widget()) widget->deleteLater();
      delete item;
    }
    // Levels come from the provider catalog for this model (Auto = the
    // provider default, nothing sent). Models whose provider reports no
    // effort values (thinking toggle/budget instead) show Auto only.
    QVector<QPair<QString, QString>> levels{{QStringLiteral("auto"), QStringLiteral("Auto")}};
    for (const QString &value : effortsFor(selected)) {
      levels.append({value, value.left(1).toUpper() + value.mid(1)});
    }
    for (const auto &level : levels) {
      auto *button = new PickerRowButton(levelsHost);
      button->setFixedHeight(26);
      button->activeRow = reasoningEffort_ == level.first;
      auto *buttonLayout = new QHBoxLayout(button);
      buttonLayout->setContentsMargins(7, 0, 7, 0);
      buttonLayout->setSpacing(6);
      buttonLayout->addWidget(pickerLabel(level.second, 12,
                                           button->activeRow ? theme().textPrimary : theme().textSecondary, button));
      buttonLayout->addStretch(1);
      if (level.first == QStringLiteral("auto")) {
        buttonLayout->addWidget(pickerLabel(QStringLiteral("Default"), 9.5, theme().textMuted, button));
      }
      connect(button, &QAbstractButton::clicked, this, [this, level, renderReasoning]() mutable {
        reasoningEffort_ = level.first;
        if (onReasoningChanged) onReasoningChanged(level.first);
        (*renderReasoning)();
        close();
      });
      button->show(); // created after the popover showed: starts hidden otherwise
      levelsLayout->addWidget(button);
    }
    levelsLayout->setEnabled(true);
    levelsHost->setUpdatesEnabled(true);
  };

  for (auto it = railButtons.constBegin(); it != railButtons.constEnd(); ++it) {
    const QString id = it.key();
    connect(it.value(), &QAbstractButton::clicked, this, [this, id, railButtons, renderList]() mutable {
      pickerFilter_ = id;
      for (auto other = railButtons.constBegin(); other != railButtons.constEnd(); ++other) {
        other.value()->setActive(other.key() == id);
      }
      (*renderList)();
    });
  }
  connect(search, &QLineEdit::textChanged, this, [renderList](const QString &) mutable { (*renderList)(); });

  pickerRenderList_ = renderList;
  pickerRenderReasoning_ = renderReasoning;
  (*renderList)();
  (*renderReasoning)();

  card->adjustSize();
  if (options_.place) {
    options_.place(card_, anchor_);
  } else {
    QWidget *host = window() ? window() : this;
    const QPoint anchorPos = anchor_->mapTo(host, QPoint(0, 0));
    const int x = qBound(4, anchorPos.x(), qMax(4, host->width() - card->width() - 4));
    int y = anchorPos.y() - card->height() - 6;
    if (y < 4) y = anchorPos.y() + anchor_->height() + 6;
    card->move(x, y);
  }
  card->show();
  card->raise();
  search->setFocus();
  open_ = true;
}


ModelPicker::ModelPicker(QWidget *parent) : QWidget(parent) {}

ModelPicker::~ModelPicker()
{
  if (catalog_) catalog_->detach(this);
}

void ModelPicker::refresh()
{
  if (!dataSource_) return;
  syncData();
  if (!open_) return;
  pickerSelected_ = currentKey();
  if (pickerRenderList_) (*pickerRenderList_)();
  if (pickerRenderReasoning_) (*pickerRenderReasoning_)();
}

QString ModelPicker::currentKey() const
{
  if (currentOverride_) {
    if (currentProvider_.isEmpty() && currentModel_.isEmpty()) return {};
    return currentProvider_ + QLatin1Char(':') + currentModel_;
  }
  if (engineId_ == QStringLiteral("claude")) return QStringLiteral("claude:") + claudeModel_;
  if (engineId_ == QStringLiteral("opencode")) {
    // House LazyCode models run on the OpenCode engine but are picked
    // (and highlighted) in the LazyCode group.
    const QString display = houseDisplayForModel(opencodeModel_);
    if (!display.isEmpty()) return QStringLiteral("website:") + display;
    return QStringLiteral("opencode:") + opencodeModel_;
  }
  if (engineId_ == QStringLiteral("antigravity")) return QStringLiteral("antigravity:") + antigravityModel_;
  return QStringLiteral("endpoint:") + endpointModel_;
}

ModelPicker *createModelPicker(QWidget *anchor, ModelCatalog *catalog,
                              const ModelPickerOptions &options)
{
  QWidget *host = anchor ? (anchor->window() ? anchor->window() : anchor) : nullptr;
  auto *picker = new ModelPicker(host);
  picker->setOptions(options);
  if (catalog) {
    picker->setDataSource([catalog] { return catalog->snapshot(); });
    picker->setCatalog(catalog);
    catalog->attach(picker);
  }
  return picker;
}

void ModelPicker::syncData()
{
  if (!dataSource_) return;
  const ModelPickerData d = dataSource_();
  engineId_ = d.engineId;
  endpointModel_ = d.endpointModel;
  recentModels_ = d.recentModels;
  endpointFetchedModels_ = d.endpointFetchedModels;
  claudeModel_ = d.claudeModel;
  opencodeModel_ = d.opencodeModel;
  antigravityModel_ = d.antigravityModel;
  websiteModels_ = d.websiteModels;
  claudeModels_ = d.claudeModels;
  endpointModels_ = d.endpointModels;
  hasClaudeKey_ = d.hasClaudeKey;
  detectedModels_ = d.detectedModels;
  detectedNotes_ = d.detectedNotes;
  providerEfforts_ = d.providerEfforts;
  endpointEfforts_ = d.endpointEfforts;
  effortsCatalogLoaded_ = d.effortsCatalogLoaded;
  currentProvider_ = d.currentProvider;
  currentModel_ = d.currentModel;
  currentEffort_ = d.currentEffort;
  currentOverride_ = d.currentOverride;
  reasoningEffort_ = currentOverride_ ? (currentEffort_.isEmpty() ? d.reasoningEffort : currentEffort_)
                                     : d.reasoningEffort;
}

QStringList ModelPicker::effortsFor(const QString &selectedKey) const
{
  const int colon = selectedKey.indexOf(QLatin1Char(':'));
  const QString engine = colon >= 0 ? selectedKey.left(colon) : QStringLiteral("endpoint");
  const QString model = colon >= 0 ? selectedKey.mid(colon + 1) : selectedKey;
  if (engine == QStringLiteral("endpoint") && endpointEfforts_.contains(model)) {
    return endpointEfforts_.value(model);
  }
  // House LazyCode models are picked by display name but catalogued
  // (models.dev / proxy) under their OpenCode upstream ids.
  QString lookupModel = model;
  if (engine == QStringLiteral("website")) {
    const QString upstream = houseUpstreamForDisplay(model);
    if (!upstream.isEmpty()) lookupModel = upstream;
  }
  if (providerEfforts_.contains(lookupModel)) return providerEfforts_.value(lookupModel);
  if (providerEfforts_.contains(model)) return providerEfforts_.value(model);
  const QString qualified = engine + QLatin1Char('/') + lookupModel;
  if (providerEfforts_.contains(qualified)) return providerEfforts_.value(qualified);
  const QString tail = lookupModel.section(QLatin1Char('/'), -1);
  if (providerEfforts_.contains(tail)) return providerEfforts_.value(tail);
  if (endpointEfforts_.contains(lookupModel)) return endpointEfforts_.value(lookupModel);
  if (endpointEfforts_.contains(tail)) return endpointEfforts_.value(tail);
  if (endpointEfforts_.contains(model)) return endpointEfforts_.value(model);
  return {};
}

void ModelPicker::close()
{
  if (!open_) return;
  open_ = false;
  if (card_) {
    card_->hide();
    card_->deleteLater();
    card_ = nullptr;
  }
  pickerRenderList_.reset();
  pickerRenderReasoning_.reset();
  if (pickerSearch_) {
    pickerSearch_->removeEventFilter(this);
    pickerSearch_ = nullptr;
  }
  if (QWidget *top = window()) top->removeEventFilter(this);
}

bool ModelPicker::eventFilter(QObject *watched, QEvent *event)
{
  if (event->type() == QEvent::KeyPress && watched == pickerSearch_) {
    auto *key = static_cast<QKeyEvent *>(event);
    const bool mod = key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier);
    if (shortcutsEnabled_ && mod && key->key() >= Qt::Key_1 && key->key() <= Qt::Key_9) {
      const int index = key->key() - Qt::Key_1;
      if (index < pickerRows_.size()) {
        const auto picked = pickerRows_.at(index);
        pickerSelected_ = picked.first + QLatin1Char(':') + picked.second;
        if (onModelSelected) onModelSelected(picked.first, picked.second);
        if (reasoningEffort_ != QStringLiteral("auto") && effortsCatalogLoaded_
            && !effortsFor(pickerSelected_).contains(reasoningEffort_)) {
          reasoningEffort_ = QStringLiteral("auto");
          if (onReasoningChanged) onReasoningChanged(reasoningEffort_);
        }
        if (pickerRenderList_) (*pickerRenderList_)();
        if (pickerRenderReasoning_) (*pickerRenderReasoning_)();
        return true;
      }
    }
  }
  if (open_ && watched == window()) {
    if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
      close();
      return true;
    }
    if (event->type() == QEvent::MouseButtonPress) {
      auto *mouse = static_cast<QMouseEvent *>(event);
      if (mouse->button() != Qt::LeftButton) return false;
      const QPoint global = mouse->globalPosition().toPoint();
      const QRect pop = card_ ? QRect(card_->mapToGlobal(QPoint(0, 0)), card_->size()) : QRect();
      const bool onAnchor = anchor_ && QRect(anchor_->mapToGlobal(QPoint(0, 0)), anchor_->size()).contains(global);
      if (!pop.contains(global) && !onAnchor) close();
    }
  }
  return QWidget::eventFilter(watched, event);
}

void Composer::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  updateResponsiveLayout();
  // Rewrap when the width changes, then resize to the wrapped content.
  grow();
  if (slash_ && slash_->isVisible()) updateSlashMenu();
}

void Composer::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const QRectF bounds = rect().adjusted(0.5, 0.5, -0.5, -0.5);
  const bool focused = input_ && input_->hasFocus();
  const QColor focus = themeFocusRing(t);

  // Soft focus ring, then the card itself. The composer sits on the
  // layout background, so it uses the elevated fill + stronger border to
  // read as a raised surface rather than a flat textbox. The focus colour
  // is the theme's focusRing override (charcoal: neutral grey) so focus
  // never renders as a stark white border.
  if (focused) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.alpha(focus, 0.10));
    painter.drawRoundedRect(bounds.adjusted(-3, -3, 3, 3), 19, 19);
  }
  painter.setPen(QPen(focused ? t.alpha(focus, 0.85) : t.borderStrong, 1));
  painter.setBrush(t.bgElevated);
  painter.drawRoundedRect(bounds, 16, 16);
}

void Composer::openAttachDialog()
{
  const QStringList files = QFileDialog::getOpenFileNames(
      this, QStringLiteral("Attach files"), QString(),
      QStringLiteral("All files (*);;Images (*.png *.jpg *.jpeg *.webp *.gif *.bmp)"));
  for (const QString &file : files) addAttachment(file);
}

void Composer::updateSlashMenu()
{
  auto *slash = static_cast<SlashMenu *>(slash_);
  if (!slash || !input_) return;
  const QString text = input_->toPlainText();
  static const QRegularExpression whitespaceRe(QStringLiteral("\\s"));
  if (!text.startsWith(QLatin1Char('/')) || whitespaceRe.match(text).hasMatch()) {
    slash->hide();
    return;
  }
  const QString query = text.mid(1).toLower();
  // composer.js SLASH_COMMANDS, in the same order. Static: rebuilt per
  // keystroke previously.
  static const QVector<SlashMenu::Entry> kCommands{
      {QStringLiteral("/model"), QStringLiteral("Switch the model for this task")},
      {QStringLiteral("/agent"), QStringLiteral("Agent mode: explore, edit files and run commands")},
      {QStringLiteral("/plan"), QStringLiteral("Plan mode: explore read-only, then approve the plan")},
      {QStringLiteral("/ask"), QStringLiteral("Ask mode: read-only answers")},
      {QStringLiteral("/compact"), QStringLiteral("Summarize and shrink this conversation")},
      {QStringLiteral("/uncompact"), QStringLiteral("Undo the last compaction (restore shadowed messages)")},
      {QStringLiteral("/clear"), QStringLiteral("Clear this conversation")},
      {QStringLiteral("/new"), QStringLiteral("Start a new task")},
      {QStringLiteral("/goal"), QStringLiteral("Set or edit the task goal")},
      {QStringLiteral("/btw"), QStringLiteral("Ask a side question in a split pane without interrupting the task")},
      {QStringLiteral("/pin"), QStringLiteral("Pin or unpin this task")},
      {QStringLiteral("/rename"), QStringLiteral("Rename this task")},
      {QStringLiteral("/files"), QStringLiteral("Toggle the project files panel")},
      {QStringLiteral("/terminal"), QStringLiteral("Toggle the terminal")},
      {QStringLiteral("/settings"), QStringLiteral("Open settings")},
      {QStringLiteral("/theme"), QStringLiteral("Switch light or dark theme")},
      {QStringLiteral("/usage"), QStringLiteral("Open the usage dashboard")},
      {QStringLiteral("/help"), QStringLiteral("List the available commands")},
      {QStringLiteral("/review"), QStringLiteral("Review changes, read-only: /review [uncommitted|staged|branch]")},
  };
  QVector<SlashMenu::Entry> all = kCommands;
  for (const auto &skill : slashSkills_) {
    all.append(SlashMenu::Entry{QStringLiteral("/skill:") + skill.first,
                                skill.second.isEmpty() ? QStringLiteral("Load this skill") : skill.second});
  }
  QVector<SlashMenu::Entry> filtered;
  for (const SlashMenu::Entry &entry : all) {
    if (entry.command.mid(1).toLower().contains(query) || entry.description.toLower().contains(query)) {
      filtered.append(entry);
    }
  }
  if (filtered.isEmpty()) {
    slash->hide();
    return;
  }
  slash->setEntries(filtered);
  // Floating popup directly above the composer card, flush with the card's
  // edges; falls back below the card when there is no room above. Parented
  // to the top-level window and positioned in window coordinates so the
  // placement is exact on every platform (see SlashMenu).
  QWidget *top = window();
  if (!top) return;
  if (slash->parentWidget() != top) slash->setParent(top);
  slash->setFixedWidth(qMax(180, width()));
  const QPoint cardPos = mapTo(top, QPoint(0, 0));
  int y = cardPos.y() - slash->height() - 8;
  if (y < 4) y = cardPos.y() + height() + 8;
  const int x = qBound(4, cardPos.x(), qMax(4, top->width() - slash->width() - 4));
  slash->move(x, y);
  slash->show();
  slash->raise();
}

void Composer::hideEvent(QHideEvent *event)
{
  QWidget::hideEvent(event);
  // The slash menu and popovers are children of the top-level window, so
  // they would outlive a view switch (home <-> task) unless hidden with
  // the composer.
  if (slash_) hideSlashMenu();
  hidePopovers();
}

void Composer::setSlashSkills(const QVector<QPair<QString, QString>> &skills)
{
  slashSkills_ = skills;
  if (slash_ && slash_->isVisible()) updateSlashMenu();
}

void Composer::setPendingSkill(const QString &name, const QString &body)
{
  pendingSkillName_ = name;
  pendingSkillBody_ = body;
}

void Composer::fillCommand(const QString &command)
{
  if (!input_ || command.isEmpty()) return;
  // Show the chosen command in the input bar (T3 behavior) instead of
  // executing it sight-unseen: the user can review it, add arguments
  // (/goal <objective>, /btw <question>), then press Enter to run it via
  // submit()'s slash parsing. The trailing space closes the menu (its
  // whitespace rule) and leaves the cursor ready for arguments; submit()
  // trims it.
  input_->setPlainText(command + QLatin1Char(' '));
  if (slash_) hideSlashMenu();
  input_->moveCursor(QTextCursor::End);
  input_->setFocus();
  grow();
  updateSend();
}

} // namespace lazycoder

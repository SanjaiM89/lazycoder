#include "ui/composer.h"

#include <memory>

#include "audio/audioservice.h"
#include "audio/audiomodels.h"
#include "core/attachmentstore.h"
#include "core/memory.h"
#include "core/permissions.h"
#include "ui/audiowidgets.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "ui/glass_prompts.h"
#include "ui/glasscontextmenu.h"
#include "core/modelpresets.h"
#include "ui/icons.h"
#include "core/tokens.h"
#include "ui/motion.h"
#include "ui/widgets.h"
#include "ui/modelcatalog.h"

#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QFocusEvent>
#include <QFrame>
#include <QFileInfo>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QScreen>
#include <QImage>
#include <QImageReader>
#include <QLinearGradient>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScrollArea>
#include <QTextBlock>
#include <QTextLayout>
#include <QTextDocument>
#include <QTimer>
#include <QToolTip>
#include <QAbstractTextDocumentLayout>
#include <QUrl>
#include <QVBoxLayout>

namespace lazycoder {

namespace {

QColor mixColor(const QColor &from, const QColor &to, qreal t)
{
  const qreal k = qBound<qreal>(0.0, t, 1.0);
  return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * k,
                          from.greenF() + (to.greenF() - from.greenF()) * k,
                          from.blueF() + (to.blueF() - from.blueF()) * k,
                          from.alphaF() + (to.alphaF() - from.alphaF()) * k);
}

// Shared hover driver for the composer's painted buttons: 120 ms OutCubic
// wash instead of an instant snap, and no timer while hidden.
class HoverButton : public QAbstractButton {
public:
  explicit HoverButton(QWidget *parent = nullptr)
      : QAbstractButton(parent),
        hoverTransition_([this](qreal value) {
          hoverT_ = value;
          update();
        })
  {
  }

protected:
  qreal hoverT() const { return hoverT_; }
  void enterEvent(QEnterEvent *event) override
  {
    QAbstractButton::enterEvent(event);
    hoverTransition_.setTarget(1.0, this);
  }
  void leaveEvent(QEvent *event) override
  {
    QAbstractButton::leaveEvent(event);
    hoverTransition_.setTarget(0.0, this);
  }
  void hideEvent(QHideEvent *event) override
  {
    hoverTransition_.snap(0.0);
    QAbstractButton::hideEvent(event);
  }

private:
  motion::HoverTransition hoverTransition_;
  qreal hoverT_ = 0.0;
};

class ComposerInput : public QPlainTextEdit {
public:
  explicit ComposerInput(QWidget *parent = nullptr) : QPlainTextEdit(parent)
  {
    setObjectName(QStringLiteral("composerInput"));
    setStyleSheet(QStringLiteral(
        "QPlainTextEdit { background: transparent; border: none; border-radius: 0; padding: 0; }"));
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setTabChangesFocus(true);
    setCursorWidth(2);
    setAccessibleName(QStringLiteral("Message input"));
    setViewportMargins(15, 13, 15, 0);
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

  void contextMenuEvent(QContextMenuEvent *event) override
  {
    const bool hasSelection = textCursor().hasSelection();
    QVector<GlassMenuItem> items;
    GlassMenuItem undo;
    undo.label = QStringLiteral("Undo");
    undo.shortcut = QStringLiteral("Ctrl+Z");
    undo.disabled = !document()->isUndoAvailable();
    undo.onSelect = [this] { this->undo(); };
    GlassMenuItem redo;
    redo.label = QStringLiteral("Redo");
    redo.shortcut = QStringLiteral("Ctrl+Shift+Z");
    redo.disabled = !document()->isRedoAvailable();
    redo.onSelect = [this] { this->redo(); };
    GlassMenuItem cut;
    cut.label = QStringLiteral("Cut");
    cut.shortcut = QStringLiteral("Ctrl+X");
    cut.disabled = !hasSelection || isReadOnly();
    cut.onSelect = [this] { this->cut(); };
    GlassMenuItem copy;
    copy.label = QStringLiteral("Copy");
    copy.shortcut = QStringLiteral("Ctrl+C");
    copy.disabled = !hasSelection;
    copy.onSelect = [this] { this->copy(); };
    GlassMenuItem paste;
    paste.label = QStringLiteral("Paste");
    paste.shortcut = QStringLiteral("Ctrl+V");
    paste.disabled = !canPaste();
    paste.onSelect = [this] { this->paste(); };
    GlassMenuItem selectAll;
    selectAll.label = QStringLiteral("Select all");
    selectAll.shortcut = QStringLiteral("Ctrl+A");
    selectAll.disabled = document()->isEmpty();
    selectAll.onSelect = [this] { this->selectAll(); };
    items << undo << redo << GlassMenuItem::separator() << cut << copy << paste
          << GlassMenuItem::separator() << selectAll;
    showGlassMenu(this, items, event->globalPos(), QStringLiteral("Edit"));
    event->accept();
  }
};

int chipAdvance(const QFont &font, const QString &text)
{
  return QFontMetrics(font).horizontalAdvance(text) + 1;
}

// Shared 28px toolbar chip: 16px icon (or 14px provider brand), 13px label,
// optional muted suffix and chevron. Hover and open states use bgActive.
class ComposerChip : public HoverButton {
public:
  enum class Tint { Text, Violet, Plan, Ask, Debug, Danger, Muted };

  explicit ComposerChip(QWidget *parent = nullptr) : HoverButton(parent)
  {
    setFixedHeight(28);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
  }

  void setChip(const QString &iconName, const QString &brandName, Tint tint,
               const QString &label, const QString &suffix = QString(),
               bool medium = false)
  {
    icon_ = iconName;
    brand_ = brandName;
    tint_ = tint;
    label_ = label;
    suffix_ = suffix;
    medium_ = medium;
    updateGeometry();
    update();
  }

  void setCompact(bool compact)
  {
    if (compact_ == compact) return;
    compact_ = compact;
    updateGeometry();
    update();
  }

  void setOpen(bool open)
  {
    if (open_ == open) return;
    open_ = open;
    update();
  }

  bool isOpen() const { return open_; }

  QSize sizeHint() const override
  {
    const int iconSize = brand_.isEmpty() ? 16 : 14;
    int w = 9 + iconSize + 6 + 16 + 9;
    if (!compact_) {
      if (!label_.isEmpty())
        w += chipAdvance(uiFont(13, medium_ ? QFont::Medium : QFont::Normal), label_) + 6;
      if (!suffix_.isEmpty()) w += chipAdvance(uiFont(13), suffix_) + 8;
    }
    return QSize(w, 28);
  }

  QSize minimumSizeHint() const override
  {
    const int iconSize = brand_.isEmpty() ? 16 : 14;
    return QSize(9 + iconSize + 6 + 16 + 9, 28);
  }

protected:
  QColor tintColor(const Theme &t) const
  {
    switch (tint_) {
    case Tint::Violet: return t.violetHover;
    case Tint::Plan: return t.modePlan;
    case Tint::Ask: return t.modeAsk;
    case Tint::Debug: return t.modeDebug;
    case Tint::Danger: return t.danger;
    case Tint::Muted: return t.textMuted;
    case Tint::Text: break;
    }
    return brand_ == QStringLiteral("lazycoder") ? t.textPrimary : t.textSecondary;
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const qreal wash = qMax(hoverT(), open_ ? 1.0 : 0.0);
    if (wash > 0.01) {
      painter.save();
      painter.setOpacity(wash);
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgActive);
        painter.drawRoundedRect(QRectF(rect()), 8, 8);
      }
      painter.restore();
    }
    const int iconSize = brand_.isEmpty() ? 16 : 14;
    const qreal ix = 9;
    const qreal iy = (height() - iconSize) / 2.0;
    const QColor tint = tintColor(t);
    if (brand_.isEmpty()) {
      paintIcon(painter, icon_, QRectF(ix, iy, iconSize, iconSize), tint, 1.5);
    } else {
      const qreal dpr = devicePixelRatioF() > 0 ? devicePixelRatioF() : 1.0;
      const QPixmap pix = brandIconPixmap(brand_, iconSize, dpr, tint);
      if (!pix.isNull())
        painter.drawPixmap(QRectF(ix, iy, iconSize, iconSize), pix, QRectF(pix.rect()));
    }
    qreal x = ix + iconSize + 6;
    if (!compact_) {
      const QFont labelFont = uiFont(13, medium_ ? QFont::Medium : QFont::Normal);
      const qreal suffixW = !suffix_.isEmpty() ? chipAdvance(uiFont(13), suffix_) + 8 : 0;
      const qreal labelAvail = width() - x - suffixW - 31;
      if (!label_.isEmpty()) {
        const qreal lw = qMin<qreal>(chipAdvance(labelFont, label_), qMax<qreal>(0, labelAvail));
        if (lw > 0) {
          painter.setFont(labelFont);
          painter.setPen(t.textPrimary);
          painter.drawText(QRectF(x, 0, lw, height()), Qt::AlignVCenter | Qt::AlignLeft,
                           QFontMetrics(labelFont).elidedText(label_, Qt::ElideRight, int(lw)));
        }
        x += qMax<qreal>(0, lw);
        if (!suffix_.isEmpty()) {
          painter.setFont(uiFont(13));
          painter.setPen(t.textMuted);
          painter.drawText(QRectF(x + 8, 0, qMax<qreal>(0, suffixW - 8), height()),
                           Qt::AlignVCenter | Qt::AlignLeft,
                           QFontMetrics(uiFont(13)).elidedText(suffix_, Qt::ElideRight,
                                                               int(qMax<qreal>(0, suffixW - 8))));
          x += suffixW;
        }
        x += 6;
      }
    }
    const qreal chevX = qBound<qreal>(9.0, x, qMax<qreal>(9.0, width() - 25.0));
    paintIcon(painter, QStringLiteral("chevron-down"), QRectF(chevX, 6, 16, 16), t.textMuted, 1.5);
    if (keyboardFocus_) {
      painter.setPen(QPen(t.violetFocus, 1.25));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 8, 8);
    }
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
  QString icon_;
  QString brand_;
  QString label_;
  QString suffix_;
  Tint tint_ = Tint::Text;
  bool medium_ = false;
  bool compact_ = false;
  bool open_ = false;
  bool keyboardFocus_ = false;
};

QString brandForModelLabel(const QString &label)
{
  const QString lower = label.toLower();
  if (lower.contains(QStringLiteral("claude"))) return QStringLiteral("claude");
  if (lower.contains(QStringLiteral("antigravity"))) return QStringLiteral("antigravity");
  if (lower.contains(QStringLiteral("opencode")) || lower.contains(QStringLiteral("muse"))
      || lower.contains(QStringLiteral("subq")))
    return QStringLiteral("opencode");
  if (lower.contains(QStringLiteral("gpt")) || lower.startsWith(QStringLiteral("o1"))
      || lower.startsWith(QStringLiteral("o3")) || lower.startsWith(QStringLiteral("o4")))
    return QStringLiteral("openai");
  return QStringLiteral("lazycoder");
}

class ModelChip : public ComposerChip {
public:
  explicit ModelChip(QWidget *parent = nullptr) : ComposerChip(parent)
  {
    setAccessibleDescription(QStringLiteral("Opens the model picker"));
    connect(this, &QAbstractButton::clicked, this, [this] { if (onPressed) onPressed(); });
    refreshContent();
  }
  std::function<void()> onPressed;
  QString label = QStringLiteral("Configure a model");
  QString effort;
  bool connected = true;

  void setLabel(const QString &text, bool isConnected)
  {
    label = text;
    connected = isConnected;
    refreshContent();
  }

  void setEffort(const QString &text)
  {
    if (effort == text) return;
    effort = text;
    refreshContent();
  }

  void refreshContent()
  {
    setChip(QString(), brandForModelLabel(label), connected ? Tint::Text : Tint::Muted,
            label, effort, true);
    setToolTip(effort.isEmpty() ? label : QStringLiteral("%1 · %2").arg(label, effort));
    setAccessibleName(QStringLiteral("Model: %1").arg(label));
  }
};

// Composer approval chip: Manual / Edits / Auto / Custom with the matching
// mode glyph (hand, edit, fast-forward, shield).
class AccessChip : public ComposerChip {
public:
  explicit AccessChip(QWidget *parent = nullptr) : ComposerChip(parent)
  {
    setAccessibleDescription(QStringLiteral("Opens the permission picker"));
    connect(this, &QAbstractButton::clicked, this, [this] { if (onPressed) onPressed(); });
    refreshContent();
  }

  std::function<void()> onPressed;
  bool read = true;
  bool write = false;
  bool commands = false;

  int count() const { return (read ? 1 : 0) + (write ? 1 : 0) + (commands ? 1 : 0); }

  QString label() const
  {
    const PermissionPreset preset = presetForAccess(read, write, commands);
    switch (preset) {
    case PermissionPreset::ReadOnly: return QStringLiteral("Manual");
    case PermissionPreset::WorkspaceWrite: return QStringLiteral("Edits");
    case PermissionPreset::FullAccess: return QStringLiteral("Auto");
    case PermissionPreset::Custom: break;
    }
    return QStringLiteral("Custom");
  }

  void refreshContent()
  {
    const PermissionPreset preset = presetForAccess(read, write, commands);
    QString icon = QStringLiteral("shield");
    Tint tint = Tint::Text;
    if (preset == PermissionPreset::ReadOnly) {
      icon = QStringLiteral("hand");
    } else if (preset == PermissionPreset::WorkspaceWrite) {
      icon = QStringLiteral("edit");
    } else if (preset == PermissionPreset::FullAccess) {
      icon = QStringLiteral("fast-forward");
      tint = Tint::Danger;
    }
    setChip(icon, QString(), tint, label());
    setToolTip(preset == PermissionPreset::Custom
                   ? QStringLiteral("Custom mix · %1 of 3 gates granted").arg(count())
                   : presetDescription(preset));
    setAccessibleName(QStringLiteral("Permissions: %1").arg(label()));
    updateGeometry();
    update();
  }

  void setCompact(bool compact)
  {
    ComposerChip::setCompact(compact);
    refreshContent();
  }
};

// Mode chip: Code (stored id "agent"), Plan, Ask, Debug.
class ModeChip : public ComposerChip {
public:
  explicit ModeChip(QWidget *parent = nullptr) : ComposerChip(parent)
  {
    setAccessibleDescription(QStringLiteral("Choose the mode"));
    connect(this, &QAbstractButton::clicked, this, [this] { if (onPressed) onPressed(); });
    setMode(QStringLiteral("agent"));
  }
  std::function<void()> onPressed;
  QString mode = QStringLiteral("agent");

  void setMode(const QString &next)
  {
    mode = (next == QStringLiteral("plan") || next == QStringLiteral("ask")
            || next == QStringLiteral("debug"))
        ? next
        : QStringLiteral("agent");
    QString label = QStringLiteral("Code");
    QString icon = QStringLiteral("hammer");
    Tint tint = Tint::Violet;
    if (mode == QStringLiteral("plan")) {
      label = QStringLiteral("Plan");
      icon = QStringLiteral("plan");
      tint = Tint::Plan;
    } else if (mode == QStringLiteral("ask")) {
      label = QStringLiteral("Ask");
      icon = QStringLiteral("ask");
      tint = Tint::Ask;
    } else if (mode == QStringLiteral("debug")) {
      label = QStringLiteral("Debug");
      icon = QStringLiteral("bug");
      tint = Tint::Debug;
    }
    setChip(icon, QString(), tint, label);
    setToolTip(QStringLiteral("Mode: %1").arg(label));
    setAccessibleName(QStringLiteral("Mode: %1").arg(label));
    updateGeometry();
    update();
  }
};

// One row of the composer mode menu: 32px, 16px icon, label and violet check.
class ModeMenuRow : public HoverButton {
public:
  ModeMenuRow(const QString &iconName, QColor tint, const QString &label, bool checked,
              QWidget *parent = nullptr)
      : HoverButton(parent), icon_(iconName), tint_(tint), label_(label)
  {
    setCheckable(true);
    setChecked(checked);
    setFixedHeight(32);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setText(label);
    setAccessibleName(label);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (hoverT() > 0.01) {
      painter.save();
      painter.setOpacity(hoverT());
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgHover);
        painter.drawRoundedRect(QRectF(rect()), 7, 7);
      }
      painter.restore();
    }
    paintIcon(painter, icon_, QRectF(8, 8, 16, 16), tint_, 1.5);
    painter.setFont(uiFont(13, QFont::Medium));
    painter.setPen(t.textPrimary);
    painter.drawText(QRectF(31, 0, width() - 58, height()), Qt::AlignVCenter | Qt::AlignLeft, label_);
    if (isChecked()) paintIcon(painter, QStringLiteral("check"), QRectF(width() - 24, 8, 16, 16),
                               t.violetHover, 1.7);
    if (keyboardFocus_) {
      painter.setPen(QPen(t.violetFocus, 1.25));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 7, 7);
    }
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
  QString icon_;
  QColor tint_;
  QString label_;
  bool keyboardFocus_ = false;
};

// One permission mode in the composer popover: icon + label, a hover wash
// and a trailing violet check on the active mode. Labels here are the
// composer's short mode names; presetLabel() stays untouched for Settings.
class AccessPresetRow : public HoverButton {
public:
  AccessPresetRow(PermissionPreset preset, bool active, QWidget *parent = nullptr)
      : HoverButton(parent), preset_(preset), active_(active)
  {
    setFixedHeight(32);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setToolTip(presetDescription(preset));
    setText(composerLabel(preset));
    setAccessibleName(composerLabel(preset));
    repaintOnThemeChange(this);
    connect(this, &QAbstractButton::clicked, this, [this] {
      if (onPick) onPick();
    });
  }
  std::function<void()> onPick;

  static QString composerLabel(PermissionPreset preset)
  {
    switch (preset) {
    case PermissionPreset::ReadOnly: return QStringLiteral("Manually approve");
    case PermissionPreset::WorkspaceWrite: return QStringLiteral("Auto-approve edits");
    case PermissionPreset::FullAccess: return QStringLiteral("Automatically approve");
    case PermissionPreset::Custom: break;
    }
    return QStringLiteral("Custom");
  }

  static QString composerIcon(PermissionPreset preset)
  {
    switch (preset) {
    case PermissionPreset::ReadOnly: return QStringLiteral("hand");
    case PermissionPreset::WorkspaceWrite: return QStringLiteral("edit");
    case PermissionPreset::FullAccess: return QStringLiteral("fast-forward");
    case PermissionPreset::Custom: break;
    }
    return QStringLiteral("shield");
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (hoverT() > 0.01) {
      painter.save();
      painter.setOpacity(hoverT());
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgActive);
        painter.drawRoundedRect(rect(), 7, 7);
      }
      painter.restore();
    }
    const bool risk = preset_ == PermissionPreset::FullAccess;
    paintIcon(painter, composerIcon(preset_), QRectF(8, (height() - 16) / 2.0, 16, 16),
              risk ? t.danger : (active_ ? t.violetHover : t.textTertiary), 1.5);
    painter.setFont(uiFont(13, active_ ? QFont::DemiBold : QFont::Medium));
    painter.setPen(active_ ? t.textPrimary : t.textSecondary);
    painter.drawText(QRectF(31, 0, width() - 58, height()), Qt::AlignVCenter | Qt::AlignLeft,
                     composerLabel(preset_));
    if (active_)
      paintIcon(painter, QStringLiteral("check"), QRectF(width() - 26, (height() - 16) / 2.0, 16, 16),
                t.violetHover, 1.7);
    if (keyboardFocus_) {
      painter.setPen(QPen(t.violetFocus, 1.25));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 7, 7);
    }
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
  PermissionPreset preset_;
  bool active_;
  bool keyboardFocus_ = false;
};

// Painted popover action row (icon + label + optional chevron): replaces the
// bare flat QPushButtons that sat at the bottom of the access and usage
// popovers.
class PopoverActionRow : public HoverButton {
public:
  PopoverActionRow(const QString &iconName, const QString &label, bool chevron = false,
                   QWidget *parent = nullptr)
      : HoverButton(parent), icon_(iconName), label_(label), chevron_(chevron)
  {
    setFixedHeight(28);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setText(label);
    setAccessibleName(label);
    repaintOnThemeChange(this);
  }

  QSize sizeHint() const override
  {
    return QSize(QFontMetrics(uiFont(12)).horizontalAdvance(label_) + 54, 28);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (hoverT() > 0.01) {
      painter.save();
      painter.setOpacity(hoverT());
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgHover);
        painter.drawRoundedRect(QRectF(rect()), 7, 7);
      }
      painter.restore();
    }
    paintIcon(painter, icon_, QRectF(8, (height() - 16) / 2.0, 16, 16),
              mixColor(t.textSecondary, t.textPrimary, hoverT()), 1.5);
    painter.setFont(uiFont(12, QFont::Medium));
    painter.setPen(mixColor(t.textSecondary, t.textPrimary, hoverT()));
    const int right = chevron_ ? 26 : 8;
    painter.drawText(QRectF(31, 0, width() - 31 - right, height()),
                     Qt::AlignVCenter | Qt::AlignLeft, label_);
    if (chevron_)
      paintIcon(painter, QStringLiteral("chevron-right"),
                QRectF(width() - 22, (height() - 14) / 2.0, 14, 14), t.textMuted, 1.5);
    if (keyboardFocus_) {
      painter.setPen(QPen(t.violetFocus, 1.25));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 7, 7);
    }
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
  QString icon_;
  QString label_;
  bool chevron_ = false;
  bool keyboardFocus_ = false;
};

// .composer-stat pill (speed / token usage), painted like the usage pill.
class StatPillButton : public QAbstractButton {
public:
  StatPillButton(const QString &text, bool liveDot, QWidget *parent = nullptr)
      : QAbstractButton(parent), text_(text), liveDot_(liveDot)
  {
    QAbstractButton::setText(text);
    setAccessibleName(text);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

  QSize sizeHint() const override
  {
    int w = QFontMetrics(uiFont(10)).horizontalAdvance(text_) + 14;
    if (liveDot_) w += 9;
    return QSize(w, 19);
  }

  void setText(const QString &text)
  {
    if (text_ == text) return;
    text_ = text;
    QAbstractButton::setText(text);
    setAccessibleName(text);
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
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 9,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgHover);
        painter.drawRoundedRect(rect(), 9, 9);
      }
    }
    qreal x = 6;
    if (liveDot_) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.violet);
      painter.drawEllipse(QPointF(x + 3, height() / 2.0), 2.5, 2.5);
      x += 9;
    }
    painter.setFont(uiFont(10));
    painter.setPen(underMouse() ? t.textPrimary : t.textMuted);
    painter.drawText(QRectF(x, 0, width() - x - 4, height()), Qt::AlignLeft | Qt::AlignVCenter, text_);
  }

private:
  QString text_;
  bool liveDot_ = false;
};

// Context ring in the status row: 12px track/arc plus percent text (or "--"
// when the exact context count is unknown). Painted as a QAbstractButton so
// the composer keeps its lazily created usagePill_ contract.
class UsageRingButton : public QAbstractButton {
public:
  explicit UsageRingButton(QWidget *parent = nullptr) : QAbstractButton(parent)
  {
    setFixedSize(60, 20);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(QStringLiteral("Context and token usage"));
    setToolTip(QStringLiteral("Context and token usage"));
    repaintOnThemeChange(this);
  }

  void setPercent(int percent)
  {
    if (percent_ == percent) return;
    percent_ = percent;
    update();
  }

  void setKnown(bool known)
  {
    if (known_ == known) return;
    known_ = known;
    update();
  }

  void setEstimated(bool estimated)
  {
    if (estimated_ == estimated) return;
    estimated_ = estimated;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF ring(2, 4, 12, 12);
    painter.setPen(QPen(t.alpha(t.textMuted, 0.35), 2));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(ring);
    if (known_ && percent_ > 0) {
      painter.setPen(QPen(t.violet, 2, Qt::SolidLine, Qt::RoundCap));
      const int span = -qRound(qMin(100, percent_) * 360.0 * 16.0 / 100.0);
      painter.drawArc(ring, 90 * 16, span);
    }
    painter.setFont(uiFont(13));
    painter.setPen(underMouse() ? t.textPrimary : t.textMuted);
    const QString text = known_
        ? QString(estimated_ ? QStringLiteral("~") : QString()) + QString::number(percent_)
              + QLatin1Char('%')
        : QStringLiteral("--");
    painter.drawText(QRectF(20, 0, width() - 20, height()), Qt::AlignVCenter | Qt::AlignLeft, text);
    if (keyboardFocus_) {
      painter.setPen(QPen(t.violetFocus, 1.25));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 4, 4);
    }
  }

  void enterEvent(QEnterEvent *) override { update(); }
  void leaveEvent(QEvent *) override { update(); }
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
  int percent_ = 0;
  bool known_ = false;
  bool estimated_ = false;
  bool keyboardFocus_ = false;
};

// Painted usage panel body: Context, Token usage, Cost (only when known) and
// Per model (only when real per-model data exists).
class UsagePanelBody : public QWidget {
public:
  explicit UsagePanelBody(const ComposerStats &stats, std::function<void()> onCompress,
                          QWidget *parent = nullptr)
      : QWidget(parent), stats_(stats)
  {
    repaintOnThemeChange(this);
    const QJsonObject &usage = stats_.sessionUsage;
    const bool hasTokens = usage.value(QStringLiteral("inputTokens")).toDouble() > 0
        || usage.value(QStringLiteral("outputTokens")).toDouble() > 0
        || usage.value(QStringLiteral("cacheReadTokens")).toDouble() > 0
        || usage.value(QStringLiteral("cacheWriteTokens")).toDouble() > 0
        || usage.value(QStringLiteral("reasoningTokens")).toDouble() > 0;
    const bool showCost = hasTokens || stats_.hasSessionCost || stats_.hasLastTurnCost
        || stats_.hasInputCost || stats_.hasOutputCost;
    const int costRows = 2 + (stats_.hasInputCost ? 1 : 0) + (stats_.hasOutputCost ? 1 : 0);
    const bool hasModels = !stats_.models.isEmpty();
    // Exact vertical accounting matching paintEvent below.
    int h = 12;
    h += 76;                              // Context: title + pair + meter + rule
    h += 202;                             // Token usage: title + 7 rows + rule
    if (showCost) h += 20 + 4 + costRows * 22 + 24; // Cost: title + rows + rule
    if (hasModels) h += 40 + int(stats_.models.size()) * 22;
    h += 44;                              // Compress context action
    h += 12;
    setFixedSize(318, qMax(140, h));
    auto *compress = new PopoverActionRow(QStringLiteral("refresh"),
                                          QStringLiteral("Compress context"), false, this);
    compress->setObjectName(QStringLiteral("compressContextButton"));
    compress->setGeometry(10, height() - 38, width() - 20, 28);
    connect(compress, &QAbstractButton::clicked, this, [onCompress] {
      if (onCompress) onCompress();
    });
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QColor head = t.textPrimary;
    const QColor dim = t.textSecondary;
    const QColor rule = t.borderTertiary;
    const qreal x = 12;
    const qreal w = width() - 24;
    qreal y = 12;
    const int right = Qt::AlignVCenter | Qt::AlignRight;

    const auto label = [&painter](const QRectF &rect, const QString &text, const QFont &font,
                                  const QColor &color, int flags = Qt::AlignVCenter | Qt::AlignLeft) {
      painter.setFont(font);
      painter.setPen(color);
      painter.drawText(rect, flags, text);
    };
    const auto estimate = [](bool estimated, const QString &text) {
      return estimated ? QStringLiteral("~") + text : text;
    };
    const auto elide = [&painter](const QRectF &rect, const QString &text, const QFont &font,
                                  const QColor &color, int flags = Qt::AlignVCenter | Qt::AlignLeft) {
      painter.setFont(font);
      painter.setPen(color);
      painter.drawText(rect, flags,
                       QFontMetrics(font).elidedText(text, Qt::ElideRight, qMax(0, int(rect.width()))));
    };
    const auto title = [&](const QString &text) {
      label(QRectF(x, y, w, 20), text, uiFont(13, QFont::Medium), head);
      y += 20;
    };
    const auto pair = [&](const QString &a, const QString &b) {
      elide(QRectF(x, y, w - 70, 22), a, uiFont(12), dim);
      label(QRectF(x, y, w, 22), b, uiFont(12), dim, right);
      y += 22;
    };
    const auto divider = [&] {
      painter.setPen(Qt::NoPen);
      painter.setBrush(rule);
      painter.drawRect(QRectF(x, y + 11, w, 1));
      y += 24;
    };
    const QJsonObject &usage = stats_.sessionUsage;
    const bool hasTokens = usage.value(QStringLiteral("inputTokens")).toDouble() > 0
        || usage.value(QStringLiteral("outputTokens")).toDouble() > 0
        || usage.value(QStringLiteral("cacheReadTokens")).toDouble() > 0
        || usage.value(QStringLiteral("cacheWriteTokens")).toDouble() > 0
        || usage.value(QStringLiteral("reasoningTokens")).toDouble() > 0;
    const bool showCost = hasTokens || stats_.hasSessionCost || stats_.hasLastTurnCost
        || stats_.hasInputCost || stats_.hasOutputCost;

    // Context
    const bool knownContext = stats_.hasContext && stats_.contextLimit > 0;
    const int pct = knownContext
        ? int(qBound<qint64>(qint64(0), stats_.contextUsed * 100 / qMax<qint64>(1, stats_.contextLimit), qint64(100)))
        : -1;
    title(QStringLiteral("Context"));
    y += 4;
    if (knownContext) {
      pair(estimate(stats_.contextEstimated,
                    QStringLiteral("%1 / %2").arg(formatTokens(stats_.contextUsed),
                                                  formatTokens(stats_.contextLimit))),
           estimate(stats_.contextEstimated, QString::number(pct) + QLatin1Char('%')));
    } else {
      pair(QStringLiteral("--"), QStringLiteral("--"));
    }
    y += 2;
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.fillTertiary);
    painter.drawRoundedRect(QRectF(x, y, w, 4), 2, 2);
    if (knownContext && pct > 0) {
      painter.setBrush(t.violet);
      painter.drawRoundedRect(QRectF(x, y, w * pct / 100.0, 4), 2, 2);
    }
    y += 4;
    divider();

    // Token usage
    const qint64 input = qint64(usage.value(QStringLiteral("inputTokens")).toDouble());
    const qint64 output = qint64(usage.value(QStringLiteral("outputTokens")).toDouble());
    const qint64 reasoning = qint64(usage.value(QStringLiteral("reasoningTokens")).toDouble());
    const qint64 cacheRead = qint64(usage.value(QStringLiteral("cacheReadTokens")).toDouble());
    const qint64 cacheWrite = qint64(usage.value(QStringLiteral("cacheWriteTokens")).toDouble());
    const qint64 total = qint64(usage.value(QStringLiteral("totalTokens")).toDouble());
    const qint64 billed = input + cacheRead + cacheWrite;
    const int cacheHit = billed > 0
        ? int(qMin<qint64>(100, qRound(double(cacheRead) / double(billed) * 100.0)))
        : -1;
    title(QStringLiteral("Token usage"));
    y += 4;
    pair(QStringLiteral("Input"), estimate(stats_.inputEstimated, formatExactTokens(input)));
    pair(QStringLiteral("Output"), estimate(stats_.outputEstimated, formatExactTokens(output)));
    pair(QStringLiteral("Reasoning"), formatExactTokens(reasoning));
    pair(QStringLiteral("Cache read"), formatExactTokens(cacheRead));
    pair(QStringLiteral("Cache write"), formatExactTokens(cacheWrite));
    pair(QStringLiteral("Cache hit"),
         cacheHit >= 0 ? QStringLiteral("%1%").arg(cacheHit) : QStringLiteral("--"));
    pair(QStringLiteral("Total"),
         estimate(stats_.inputEstimated || stats_.outputEstimated,
                  formatExactTokens(total > 0 ? total : stats_.sessionTokens)));
    divider();

    // Cost: provider-reported or user-priced; free is $0.00, unknown is —.
    if (showCost) {
      title(QStringLiteral("Cost"));
      y += 4;
      pair(QStringLiteral("Session"),
           stats_.hasSessionCost ? formatUsd(stats_.sessionCost) : QStringLiteral("\u2014"));
      pair(QStringLiteral("Last turn"),
           stats_.hasLastTurnCost ? formatUsd(stats_.lastTurnCost) : QStringLiteral("\u2014"));
      if (stats_.hasInputCost)
        pair(QStringLiteral("Input cost"), formatUsd(stats_.inputCost));
      if (stats_.hasOutputCost)
        pair(QStringLiteral("Output cost"), formatUsd(stats_.outputCost));
      divider();
    }

    // Per model
    if (!stats_.models.isEmpty()) {
      title(QStringLiteral("Per model"));
      y += 4;
      const QColor shades[] = {t.violetHover, t.violet, t.alpha(t.violet, 0.55), t.textMuted};
      double totalCost = 0;
      qint64 totalTokens = 0;
      for (const ComposerModelUsage &m : stats_.models) {
        if (m.hasCost) totalCost += m.cost;
        totalTokens += m.input + m.output;
      }
      const bool byCost = totalCost > 0;
      const double totalWeight = byCost ? totalCost : double(totalTokens);
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.fillTertiary);
      painter.drawRoundedRect(QRectF(x, y, w, 6), 3, 3);
      qreal sx = x;
      for (int i = 0; i < stats_.models.size(); ++i) {
        const ComposerModelUsage &m = stats_.models[i];
        const double weight = byCost ? (m.hasCost ? m.cost : 0.0) : double(m.input + m.output);
        if (totalWeight <= 0 || weight <= 0) continue;
        const qreal seg = w * weight / totalWeight;
        painter.setBrush(shades[qMin(i, 3)]);
        painter.drawRoundedRect(QRectF(sx, y, seg, 6), 1.5, 1.5);
        sx += seg;
      }
      y += 6 + 10;
      for (int i = 0; i < stats_.models.size(); ++i) {
        const ComposerModelUsage &m = stats_.models[i];
        painter.setPen(Qt::NoPen);
        painter.setBrush(shades[qMin(i, 3)]);
        painter.drawEllipse(QRectF(x, y + 8, 6, 6));
        const QString prefix = m.estimated ? QStringLiteral("~") : QString();
        QString numbers = QStringLiteral("%1%2 in · %3%4 out")
                              .arg(prefix, formatTokens(m.input), prefix, formatTokens(m.output));
        if (m.hasCost) numbers += QStringLiteral("   ") + formatUsd(m.cost);
        const QFont numFont = uiFont(12);
        const int nw = QFontMetrics(numFont).horizontalAdvance(numbers);
        elide(QRectF(x + 16, y, qMax<qreal>(20, w - 26 - nw), 22), m.name, uiFont(12), head);
        label(QRectF(x, y, w, 22), numbers, numFont, dim, right);
        y += 22;
      }
    }
  }

private:
  ComposerStats stats_;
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
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_StyledBackground, false);
    auto *shadow = new QGraphicsDropShadowEffect(this);
    shadow->setBlurRadius(28);
    shadow->setOffset(0, 10);
    shadow->setColor(theme().shadowLg);
    setGraphicsEffect(shadow);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this,
            [shadow] { shadow->setColor(theme().shadowLg); });
    repaintOnThemeChange(this);
  }

  // Optional inner decoration (picker rail/footer washes), clipped to the
  // rounded card so children never paint square corners over the radius.
  std::function<void(QPainter &, const QRectF &)> decorate;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const bool glass = backdrop::surface(this, painter, r, 10, backdrop::Level::Popup);
    if (!glass) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.bgElevated);
      painter.drawRoundedRect(r, 10, 10);
    }
    if (decorate) {
      QPainterPath clip;
      clip.addRoundedRect(r, 10, 10);
      painter.save();
      painter.setClipPath(clip);
      decorate(painter, r);
      painter.restore();
    }
    if (!glass) {
      painter.setPen(QPen(t.border, 1));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(r, 10, 10);
    }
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
  titleLabel->setFont(uiFont(10, QFont::DemiBold));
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
  int x = qBound(4, anchorPos.x(), qMax(4, host->width() - pop->width() - 4));
  int y = anchorPos.y() - pop->height() - 9;
  if (y < 4) y = anchorPos.y() + anchorRect.height() + 9;
  y = qBound(4, y, qMax(4, host->height() - pop->height() - 4));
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
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setFont(uiFont(11));
    setMouseTracking(true);
    auto *shadow = new QGraphicsDropShadowEffect(this);
    shadow->setBlurRadius(28);
    shadow->setOffset(0, 10);
    shadow->setColor(theme().shadowLg);
    setGraphicsEffect(shadow);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this,
            [shadow] { shadow->setColor(theme().shadowLg); });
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
    if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, backdrop::Level::Popup)) {
      painter.setPen(QPen(t.borderTertiary, 1));
      painter.setBrush(t.bgElevated);
      painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
    }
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
    const QFontMetrics descFm(uiFont(11));
    for (int v = 0; v < visible; ++v) {
      const int i = first + v;
      const QRectF row(5, 5 + v * 28, width() - 10, 28);
      if (i == selected) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.violetSoft);
        painter.drawRoundedRect(row, 5, 5);
      }
      painter.setFont(codeFont(10.5));
      painter.setPen(i == selected ? t.violet : t.textSecondary);
      painter.drawText(row.adjusted(8, 0, -180, 0), Qt::AlignVCenter | Qt::AlignLeft, entries[i].command);
      painter.setFont(uiFont(11));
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

class SendButton : public HoverButton {
public:
  explicit SendButton(QWidget *parent = nullptr) : HoverButton(parent)
  {
    setFixedSize(26, 26);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    repaintOnThemeChange(this);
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
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (isDown()) {
      painter.translate(r.center());
      painter.scale(0.94, 0.94);
      painter.translate(-r.center());
    }
    QLinearGradient gradient(r.topLeft(), r.topRight());
    const qreal hot = isEnabled() ? hoverT() : 0.0;
    gradient.setColorAt(0, mixColor(t.violetGradientStart, t.violetHover, hot));
    gradient.setColorAt(1, mixColor(t.violetGradientEnd, t.violet, hot));
    painter.setPen(Qt::NoPen);
    painter.setBrush(gradient);
    if (!isEnabled()) painter.setOpacity(0.38);
    painter.drawEllipse(r);
    painter.setOpacity(1.0);
    paintIcon(painter, stop ? QStringLiteral("stop") : QStringLiteral("arrow-up"),
              QRectF(5, 5, 16, 16), t.violetFg, 1.7);
    if (keyboardFocus_) {
      painter.setPen(QPen(t.violetFocus, 1.4));
      painter.setBrush(Qt::NoBrush);
      painter.drawEllipse(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75));
    }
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
  bool busy_ = false;
  bool canSend_ = false;
  bool keyboardFocus_ = false;
};

class PlusButton : public HoverButton {
public:
  explicit PlusButton(QWidget *parent = nullptr) : HoverButton(parent)
  {
    setFixedSize(28, 28);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(QStringLiteral("Add attachment"));
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (isDown()) {
      painter.translate(r.center());
      painter.scale(0.94, 0.94);
      painter.translate(-r.center());
    }
    if (!backdrop::surface(this, painter, r, r.width() / 2, backdrop::Level::Control)) {
      painter.setPen(QPen(mixColor(t.borderStrong, t.violetFocus, hoverT() * 0.5), 1));
      painter.setBrush(mixColor(t.bgElevated, t.bgHover, hoverT()));
      painter.drawEllipse(r);
    }
    paintIcon(painter, QStringLiteral("plus"), QRectF(6, 6, 16, 16), t.textPrimary, 1.7);
    if (keyboardFocus_) {
      painter.setPen(QPen(t.violetFocus, 1.4));
      painter.setBrush(Qt::NoBrush);
      painter.drawEllipse(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75));
    }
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
  bool keyboardFocus_ = false;
};

// Decode at (near) display size instead of full resolution: building a
// 104px thumbnail from a pasted 4K screenshot used to decode ~33MB first.
// QImageReader honours setScaledSize for JPEG/PNG/WebP; formats that can't
// scale during decode simply return the full image and callers downscale.
// Pixel counts are bounded so a decompression bomb cannot exhaust memory.
qint64 thumbnailPixelLimit()
{
  const qint64 budgetPixels = qMax<qint64>(4'000'000, memory::thumbnailCacheBudgetBytes() / 4);
  return qMin<qint64>(memory::maxDecodePixels(), budgetPixels);
}

QImage loadImageScaled(const QByteArray &data, int maxDim)
{
  if (data.isEmpty()) return {};
  QBuffer buffer;
  buffer.setData(data);
  if (!buffer.open(QIODevice::ReadOnly)) return {};
  QImageReader reader(&buffer);
  const QSize size = reader.size();
  if (size.isValid() && size.width() > 0 && size.height() > 0) {
    const qint64 pixels = qint64(size.width()) * qint64(size.height());
    if (pixels > thumbnailPixelLimit()) return {};
    if (qMax(size.width(), size.height()) > maxDim) {
      const QSize scaled = size.scaled(maxDim, maxDim, Qt::KeepAspectRatio);
      if (scaled.isValid() && scaled != size) reader.setScaledSize(scaled);
    }
  }
  const QImage image = reader.read();
  if (image.isNull()) return {};
  if (qint64(image.width()) * qint64(image.height()) > thumbnailPixelLimit()) return {};
  return image;
}

// Thumbnail from a path (large images stay path-only attachments; decoding
// at display size keeps 1TB/huge images from ever entering memory whole).
QImage loadImageScaledFromPath(const QString &path, int maxDim)
{
  if (path.isEmpty()) return {};
  QImageReader reader(path);
  reader.setAutoTransform(true);
  const QSize size = reader.size();
  if (size.isValid() && size.width() > 0 && size.height() > 0) {
    const qint64 pixels = qint64(size.width()) * qint64(size.height());
    if (pixels > thumbnailPixelLimit()) return {};
    if (pixels * 4 > memory::thumbnailCacheBudgetBytes()
        && !memory::canAdmit(pixels * 4, memory::Priority::Background)) {
      return {};
    }
    if (qMax(size.width(), size.height()) > maxDim) {
      const QSize scaled = size.scaled(maxDim, maxDim, Qt::KeepAspectRatio);
      if (scaled.isValid() && scaled != size) reader.setScaledSize(scaled);
    }
  }
  const QImage image = reader.read();
  if (image.isNull()) return {};
  if (qint64(image.width()) * qint64(image.height()) > thumbnailPixelLimit()) return {};
  return image;
}

bool imageSuffix(const QString &suffix)
{
  static const QStringList suffixes{QStringLiteral("png"), QStringLiteral("jpg"),
                                    QStringLiteral("jpeg"), QStringLiteral("webp"),
                                    QStringLiteral("gif"), QStringLiteral("bmp")};
  return suffixes.contains(suffix.toLower());
}

QString imageMimeForSuffix(const QString &suffix)
{
  const QString lower = suffix.toLower();
  if (lower == QStringLiteral("png")) return QStringLiteral("image/png");
  if (lower == QStringLiteral("gif")) return QStringLiteral("image/gif");
  if (lower == QStringLiteral("webp")) return QStringLiteral("image/webp");
  if (lower == QStringLiteral("bmp")) return QStringLiteral("image/bmp");
  return QStringLiteral("image/jpeg");
}

QString formatAttachmentSize(qint64 bytes)
{
  static const char *const units[] = {"B", "KB", "MB", "GB", "TB"};
  double value = double(qMax<qint64>(0, bytes));
  int unit = 0;
  while (value >= 1024.0 && unit < 4) {
    value /= 1024.0;
    ++unit;
  }
  const QString number = unit == 0 ? QString::number(qint64(value))
                                   : QString::number(value, 'f', 1);
  return number + QLatin1Char(' ') + QString::fromLatin1(units[unit]);
}

class AttachmentChip : public QWidget {
public:
  AttachmentChip(const QString &name, const QPixmap &thumbnail, QWidget *parent = nullptr)
      : QWidget(parent), name_(name), thumbnail_(thumbnail)
  {
    setFixedHeight(26);
    setToolTip(name);
    // Reachable with Tab; the ring then shows Delete/Backspace removes it.
    setFocusPolicy(Qt::TabFocus);
    setAccessibleName(name);
    setAccessibleDescription(QStringLiteral("Attachment. Press Delete to remove."));
  }
  std::function<void()> onRemove;
  QSize sizeHint() const override
  {
    return QSize(qMin(200, QFontMetrics(uiFont(11)).horizontalAdvance(name_) + 40), 26);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF chipBounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, painter, chipBounds, 7, backdrop::Level::Control)) {
      painter.setPen(QPen(t.borderTertiary, 1));
      painter.setBrush(t.bgSubtle);
      painter.drawRoundedRect(chipBounds, 7, 7);
    }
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
    painter.setFont(uiFont(11));
    painter.setPen(t.textSecondary);
    const QRectF textRect(24, 0, width() - 44, height());
    painter.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                     QFontMetrics(uiFont(11)).elidedText(name_, Qt::ElideMiddle, int(textRect.width())));
    paintIcon(painter, QStringLiteral("close"), QRectF(width() - 17, 8, 9, 9), t.textMuted);
    if (hasFocus()) paintHIGFocusRing(painter, QRectF(rect()).adjusted(1, 1, -1, -1), 7);
  }

  void keyPressEvent(QKeyEvent *event) override
  {
    if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) && onRemove) {
      onRemove();
      return;
    }
    QWidget::keyPressEvent(event);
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
    close_->setFixedSize(24, 24);
    close_->setRadius(12);
    close_->setActive(true);
    close_->setToolTip(QStringLiteral("Remove attachment"));
    close_->move(thumbW_ - 8, 0);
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

} // namespace

// Image records become thumbnail cards; everything else keeps the pill.
// Decoded thumbnails are cached by attachment content so refreshing the row
// (add/remove) never re-decodes the same 5MB base64 image or huge file.
QWidget *Composer::makeAttachmentWidget(const QJsonObject &record)
{
  const QString name = record.value(QStringLiteral("name")).toString();
  const QString dataUrl = record.value(QStringLiteral("dataUrl")).toString();
  const QString mime = record.value(QStringLiteral("mime")).toString();
  const QString path = record.value(QStringLiteral("path")).toString();
  const QString contextId = record.value(QStringLiteral("contextId")).toString();
  const QFileInfo pathInfo(path);
  QString contentKey;
  if (!path.isEmpty() && pathInfo.exists()) {
    contentKey = QStringLiteral("p:") + path + QLatin1Char('|')
        + QString::number(pathInfo.size()) + QLatin1Char('|')
        + QString::number(pathInfo.lastModified().toMSecsSinceEpoch());
  } else if (!dataUrl.isEmpty()) {
    contentKey = QStringLiteral("d:") + QString::number(qHash(dataUrl), 16)
        + QLatin1Char('|') + QString::number(dataUrl.size());
  }
  const QString cacheKey = contextId.isEmpty()
      ? contentKey
      : contextId + QLatin1Char('|') + contentKey;
  if (!cacheKey.isEmpty()) {
    const auto cached = attachmentThumbs_.constFind(cacheKey);
    if (cached != attachmentThumbs_.constEnd() && !cached.value().isNull())
      return new ImageAttachmentThumb(cached.value(), name, attachmentHost_);
  }

  QImage image;
  const int comma = int(dataUrl.indexOf(QLatin1Char(',')));
  if (dataUrl.startsWith(QStringLiteral("data:image/")) && comma > 0) {
    const qint64 estimated = (dataUrl.size() - comma) * 3 / 4;
    if (memory::canAdmit(estimated * 2, memory::Priority::Foreground)) {
      image = loadImageScaled(QByteArray::fromBase64(dataUrl.mid(comma + 1).toLatin1()), 256);
    }
  } else if (!path.isEmpty() && pathInfo.exists()
             && (mime.startsWith(QStringLiteral("image/")) || imageSuffix(pathInfo.suffix()))
             && memory::pressure() != memory::Pressure::Critical) {
    image = loadImageScaledFromPath(path, 256);
  }
  if (!image.isNull()) {
    const QPixmap thumb = QPixmap::fromImage(image);
    if (!cacheKey.isEmpty() && memory::pressure() != memory::Pressure::Critical) {
      const qint64 bytes = qint64(thumb.width()) * qint64(thumb.height()) * 4;
      if (attachmentThumbBytes_ + bytes > memory::thumbnailCacheBudgetBytes()) {
        attachmentThumbs_.clear();
        attachmentThumbBytes_ = 0;
      }
      if (memory::canAdmit(bytes, memory::Priority::Background)) {
        attachmentThumbs_.insert(cacheKey, thumb);
        attachmentThumbBytes_ += bytes;
      }
    }
    return new ImageAttachmentThumb(thumb, name, attachmentHost_);
  }
  return new AttachmentChip(name, QPixmap(), attachmentHost_);
}

Composer::Composer(QWidget *parent, bool compact)
    : QWidget(parent),
      focusTransition_([this](qreal value) {
        focusT_ = value;
        update();
      }),
      compact_(compact)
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
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  auto *cardLayout = new QVBoxLayout;
  cardLayout->setContentsMargins(1, 1, 1, 1);
  cardLayout->setSpacing(10);
  layout->addLayout(cardLayout);

  attachmentHost_ = new QWidget(this);
  auto *attachmentLayout = new QGridLayout(attachmentHost_);
  attachmentLayout->setContentsMargins(10, 8, 10, 0);
  attachmentLayout->setSpacing(6);
  attachmentLayout->setColumnStretch(3, 1);
  attachmentHost_->hide();
  cardLayout->addWidget(attachmentHost_);

  audioDownloadBar_ = new audio::AudioDownloadBar(this);
  cardLayout->addWidget(audioDownloadBar_);

  audioLiveRow_ = new QWidget(this);
  audioLiveRow_->setObjectName(QStringLiteral("audioLiveRow"));
  auto *audioLiveLayout = new QHBoxLayout(audioLiveRow_);
  audioLiveLayout->setContentsMargins(14, 0, 14, 0);
  audioLiveLayout->setSpacing(8);
  audioWave_ = new audio::AudioWaveWidget(audioLiveRow_);
  audioLiveLayout->addWidget(audioWave_, 1);
  audioLiveLabel_ = new QLabel(QStringLiteral("Listening…"), audioLiveRow_);
  audioLiveLabel_->setFont(uiFont(11));
  {
    QPalette palette = audioLiveLabel_->palette();
    palette.setColor(QPalette::WindowText, theme().textMuted);
    audioLiveLabel_->setPalette(palette);
  }
  audioLiveLayout->addWidget(audioLiveLabel_, 0, Qt::AlignVCenter);
  audioLiveRow_->hide();
  cardLayout->addWidget(audioLiveRow_);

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
  input->setFont(uiFont(14));
  input->document()->setDocumentMargin(0);
  updateInputPalette();
  input->setMinimumHeight(46);
  input->setMaximumHeight(210);
  input->installEventFilter(this);
  cardLayout->addWidget(input);

  // 40px status row under the card: location/branch on the left, speed,
  // token totals, cost and the context ring on the right.
  statusRow_ = new QWidget(this);
  statusRow_->setObjectName(QStringLiteral("statusRow"));
  statusRow_->setFixedHeight(26);
  auto *statusLayout = new QHBoxLayout(statusRow_);
  statusLayout->setContentsMargins(10, 0, 8, 0);
  statusLayout->setSpacing(8);

  statusLeft_ = new QWidget(statusRow_);
  auto *leftLayout = new QHBoxLayout(statusLeft_);
  leftLayout->setContentsMargins(0, 0, 0, 0);
  leftLayout->setSpacing(6);
  auto *folderIcon = new QLabel(statusLeft_);
  statusFolderIcon_ = folderIcon;
  folderIcon->setPixmap(iconPixmap(QStringLiteral("folder"), 14, theme().textMuted, devicePixelRatioF()));
  folderIcon->setFixedSize(16, 16);
  leftLayout->addWidget(folderIcon);
  statusLocationLabel_ = new QLabel(QStringLiteral("Local"), statusLeft_);
  statusLocationLabel_->setFont(uiFont(13));
  leftLayout->addWidget(statusLocationLabel_);
  leftLayout->addSpacing(10);
  auto *branchIcon = new QLabel(statusLeft_);
  branchIcon->setPixmap(iconPixmap(QStringLiteral("git-branch"), 14, theme().textMuted, devicePixelRatioF()));
  branchIcon->setFixedSize(16, 16);
  statusBranchIcon_ = branchIcon;
  leftLayout->addWidget(branchIcon);
  statusBranchLabel_ = new QLabel(QString(), statusLeft_);
  statusBranchLabel_->setFont(uiFont(13));
  leftLayout->addWidget(statusBranchLabel_);
  statusLayout->addWidget(statusLeft_);
  statusLayout->addStretch(1);

  statsHost_ = new QWidget(statusRow_);
  auto *statsLayout = new QHBoxLayout(statsHost_);
  statsLayout->setContentsMargins(0, 0, 0, 0);
  statsLayout->setSpacing(10);
  statusInputLabel_ = new QLabel(QString(), statsHost_);
  statusInputLabel_->setFont(uiFont(13));
  statusOutputLabel_ = new QLabel(QString(), statsHost_);
  statusOutputLabel_->setFont(uiFont(13));
  statusCostLabel_ = new QLabel(QString(), statsHost_);
  statusCostLabel_->setFont(uiFont(13));
  statsLayout->addWidget(statusInputLabel_);
  statsLayout->addWidget(statusOutputLabel_);
  statsLayout->addWidget(statusCostLabel_);
  sessionStatsLabel_ = new QLabel(QString(), statsHost_);
  sessionStatsLabel_->setFont(uiFont(10));
  sessionStatsLabel_->hide();
  statsLayout->addWidget(sessionStatsLabel_);
  statusLayout->addWidget(statsHost_);
  updateStatusRow();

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
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
    refreshTokenSelections();
    updateInputPalette();
    updateStatusRow();
    update();
  });

  connect(input->document(), &QTextDocument::contentsChanged, this, [this] {
    grow();
    updateSend();
    updateSlashMenu();
  });
  connect(input->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
          this, [this] { grow(); });

  auto *bar = new QHBoxLayout;
  bar->setContentsMargins(8, 0, 9, 7);
  bar->setSpacing(0);

  auto *plus = new PlusButton(this);
  attach_ = plus;
  plus->setToolTip(QStringLiteral("Add files"));
  connect(plus, &QAbstractButton::clicked, this, &Composer::openAttachDialog);
  bar->addWidget(plus, 0);
  bar->addSpacing(4);

  auto *mode = new ModeChip(this);
  modeSwitchWidget_ = mode;
  mode->setObjectName(QStringLiteral("modeChip"));
  mode->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  mode->onPressed = [this] {
    if (auto *chip = static_cast<ModeChip *>(modeSwitchWidget_); !chip || !chip->isEnabled()) return;
    showModeMenu();
  };
  bar->addWidget(mode, 0);

  auto *model = new ModelChip(this);
  modelChip_ = model;
  model->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  model->setMaximumWidth(210);
  model->setMinimumWidth(56);
  model->onPressed = [this] { showModelPopover(); };
  bar->addWidget(model, 0);

  bar->addStretch(1);

  auto *access = new AccessChip(this);
  accessChip_ = access;
  access->setObjectName(QStringLiteral("accessChip"));
  access->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  access->onPressed = [this] { showAccessPopover(); };
  bar->addWidget(access, 0);
  bar->addSpacing(6);

  auto *mic = new audio::MicButton(this);
  mic_ = mic;
  connect(mic, &QAbstractButton::clicked, this, &Composer::onAudioMicClicked);
  connect(mic, &audio::MicButton::settingsRequested, this, [this] {
    if (!audioRecording_) showAudioSetup();
  });
  bar->addWidget(mic, 0);
  bar->addSpacing(4);

  setAcceptDrops(true);

  auto *send = new SendButton(this);
  send_ = send;
  connect(send, &QAbstractButton::clicked, this, [this] {
    if (!input_->toPlainText().trimmed().isEmpty() || !attachments_.isEmpty()) submit();
    else if (busy_) emit stopRequested();
  });
  bar->addWidget(send, 0);

  cardLayout->addLayout(bar);
  layout->addWidget(statusRow_);

  auto &audioService = audio::AudioService::instance();
  connect(&audioService, &audio::AudioService::downloadProgress, this,
          [this](qint64 received, qint64 total, const QString &fileName) {
            if (audioDownloadBar_) audioDownloadBar_->showProgress(received, total, fileName);
            updateAudioUi();
          });
  connect(&audioService, &audio::AudioService::downloadStateChanged, this,
          [this](audio::TinyAsrModelManager::State state, const QString &message) {
            if (!audioDownloadBar_) return;
            if (state == audio::TinyAsrModelManager::State::Downloading) {
              if (!audioDownloadBar_->isVisible())
                audioDownloadBar_->showMessage(message.isEmpty() ? QStringLiteral("Downloading TinyASR…") : message);
            } else if (state == audio::TinyAsrModelManager::State::Extracting) {
              audioDownloadBar_->showMessage(message, false, false);
            } else if (state == audio::TinyAsrModelManager::State::Installed) {
              audioDownloadBar_->showMessage(
                  QStringLiteral("TinyASR installed — click the mic to start dictating"), false, true);
              QTimer::singleShot(6000, this, [this] {
                if (!audioRecording_ && audioDownloadBar_
                    && !audio::AudioService::instance().modelManager()->isBusy())
                  audioDownloadBar_->hide();
              });
            } else if (state == audio::TinyAsrModelManager::State::Failed) {
              audioDownloadBar_->showMessage(message, true, false);
            } else if (state == audio::TinyAsrModelManager::State::Cancelled
                       || state == audio::TinyAsrModelManager::State::Idle) {
              audioDownloadBar_->hide();
            }
            updateAudioUi();
          });
  connect(&audioService, &audio::AudioService::downloadInstalled, this,
          [this](const QString &) { updateAudioUi(); });
  connect(&audioService, &audio::AudioService::downloadFailed, this,
          [this](const QString &error) {
            if (audioDownloadBar_) audioDownloadBar_->showMessage(error, true, false);
            updateAudioUi();
          });
  connect(&audioService, &audio::AudioService::downloadCancelled, this, [this] {
    if (audioDownloadBar_) audioDownloadBar_->hide();
    updateAudioUi();
  });
  connect(audioDownloadBar_, &audio::AudioDownloadBar::closeRequested, this, [this] {
    auto &service = audio::AudioService::instance();
    if (service.modelManager()->isBusy()) service.cancelInstall();
    else if (audioDownloadBar_) audioDownloadBar_->hide();
    updateAudioUi();
  });
  connect(&audioService, &audio::AudioService::dictationStateChanged, this,
          [this](audio::AudioService::DictationState, const QString &) { updateAudioUi(); });
  connect(&audioService, &audio::AudioService::detectedLanguageChanged, this,
          [this](const QString &languageCode, const QString &) {
            if (!audioRecording_ || !audioLiveLabel_) return;
            if (audio::isAudioLanguageAuto(languageCode)) {
              audioLiveLabel_->setText(QStringLiteral("Listening · Auto-detecting language…"));
            } else {
              const bool wasAuto = audio::isAudioLanguageAuto(
                  audio::AudioService::instance().preferences().language);
              audioLiveLabel_->setText(
                  wasAuto ? QStringLiteral("Listening · %1 (auto)")
                                .arg(audio::languageDisplayName(languageCode))
                          : QStringLiteral("Listening · %1")
                                .arg(audio::languageDisplayName(languageCode)));
            }
          });
  connect(&audioService, &audio::AudioService::transcriptChanged, this,
          [this](const QString &committed, const QString &partial) {
            if (!audioRecording_) return;
            audioLiveCommitted_ = committed;
            audioLivePartial_ = partial;
            applyLiveAudioText();
          });
  connect(&audioService, &audio::AudioService::finalTranscript, this,
          [this](const QString &text) {
            if (!audioRecording_) return;
            audioFinalReceived_ = true;
            audioLiveCommitted_ = text;
            audioLivePartial_.clear();
            if (text.trimmed().isEmpty()) restoreAudioBaseText();
            else applyLiveAudioText();
            finishAudioUi();
          });
  connect(&audioService, &audio::AudioService::levelChanged, this, [this](qreal level) {
    if (audioWave_) audioWave_->setLevel(level);
  });
  connect(&audioService, &audio::AudioService::dictationCancelled, this, [this] {
    if (!audioRecording_) return;
    restoreAudioBaseText();
    finishAudioUi();
  });
  connect(&audioService, &audio::AudioService::errorOccurred, this, [this](const QString &error) {
    if (audioRecording_) {
      restoreAudioBaseText();
      finishAudioUi();
    }
    if (audioLiveRow_ && audioLiveLabel_) {
      audioLiveLabel_->setText(QStringLiteral("Voice input: %1").arg(error));
      audioLiveRow_->show();
      QTimer::singleShot(4500, this, [this] {
        if (!audioRecording_ && audioLiveRow_) audioLiveRow_->hide();
      });
    }
  });

  grow();
  updateSend();
  updateStatusRow();
  updateResponsiveLayout();
  updateAudioUi();
}

void Composer::grow()
{
  if (!input_) return;
  constexpr int verticalPadding = 19;
  const int lineFloor = qCeil(QFontMetricsF(input_->font()).lineSpacing() + verticalPadding);
  const int minimum = qMax(46, lineFloor);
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
  int wanted = qBound(minimum, int(content) + verticalPadding, 210);
  // Layout-driven height (T3-style): once the width is stable, the
  // document's own layout height is authoritative — it accounts for
  // trailing newlines and wraps the custom counter can miss. On the
  // first pass at a new width layout heights may be stale (the old
  // pin-at-max bug), so the custom count governs until the relayout
  // pass at the same width (documentSizeChanged re-runs grow()).
  const qreal docHeight = input_->document()->size().height();
  if (viewportWidth == growWidth_ && docHeight > 0)
    wanted = qMax(wanted, qBound(minimum, int(docHeight) + verticalPadding, 210));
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
        || command == QStringLiteral("/plan") || command == QStringLiteral("/debug")) {
      clear();
      setMode(command.mid(1));
      emit modeChanged(mode_);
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
    QJsonObject fileRecord{{QStringLiteral("name"), name}, {QStringLiteral("path"), path}};
    if (mime.startsWith(QStringLiteral("image/"))) {
      fileRecord[QStringLiteral("mime")] = mime;
      const QString dataUrl = attachment.value(QStringLiteral("dataUrl")).toString();
      if (!dataUrl.isEmpty()) fileRecord[QStringLiteral("dataUrl")] = dataUrl;
      const QJsonValue sizeValue = attachment.value(QStringLiteral("size"));
      if (sizeValue.isDouble()) fileRecord[QStringLiteral("size")] = sizeValue;
      files.append(fileRecord);
      continue;
    }
    const qint64 fileSize = QFileInfo(path).size();
    if (fileSize >= 0) fileRecord[QStringLiteral("size")] = double(fileSize);
    files.append(fileRecord);
    constexpr qint64 kTextInlineLimit = 200 * 1024;
    if (fileSize > kTextInlineLimit) {
      // Extreme files (multi-GB PDFs/videos/etc.) stay path references: never
      // read their bytes just to build the outgoing message.
      content += QStringLiteral("\n\n[Attached file: %1 (%2) at %3 — not inlined; read it with your file tools]")
                     .arg(name, formatAttachmentSize(fileSize), path);
      continue;
    }
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
      QByteArray data = file.read(kTextInlineLimit + 1);
      const bool truncated = data.size() > kTextInlineLimit;
      if (truncated) data.resize(kTextInlineLimit);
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
  if (audioRecording_) {
    audioRecording_ = false;
    audio::AudioService::instance().cancelDictation();
  }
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
  if (audioRecording_) {
    audioRecording_ = false;
    audioFinalReceived_ = false;
    audio::AudioService::instance().cancelDictation();
    if (audioWave_) audioWave_->setActive(false);
    if (audioLiveRow_) audioLiveRow_->hide();
    updateAudioUi();
  }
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

void Composer::setBackdropActive(bool active)
{
  if (backdropActive_ == active) return;
  backdropActive_ = active;
  update();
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

void Composer::updateInputPalette()
{
  if (!input_) return;
  const Theme &t = theme();
  QPalette palette = input_->palette();
  palette.setColor(QPalette::Base, Qt::transparent);
  palette.setColor(QPalette::Text, t.textPrimary);
  palette.setColor(QPalette::PlaceholderText, t.textMuted);
  // Violet selection with white text, per the composer design.
  palette.setColor(QPalette::Highlight, t.violet);
  palette.setColor(QPalette::HighlightedText, t.selectionFg);
  input_->setPalette(palette);
}

void Composer::updateStatusRow()
{
  if (!statusRow_) return;
  const Theme &t = theme();
  const bool visible = statusRowVisible_;
  statusRow_->setVisible(visible);
  if (!visible) return;
  const int w = width();
  const bool wide = w <= 0 || w >= 560;

  const auto setColor = [](QLabel *label, const QColor &color) {
    if (!label) return;
    QPalette palette = label->palette();
    palette.setColor(QPalette::WindowText, color);
    label->setPalette(palette);
  };
  if (statusLeft_) {
    statusLeft_->setVisible(wide);
    const qreal dpr = devicePixelRatioF() > 0 ? devicePixelRatioF() : 1.0;
    if (statusFolderIcon_)
      statusFolderIcon_->setPixmap(iconPixmap(QStringLiteral("folder"), 14, t.textMuted, dpr));
    if (statusBranchIcon_)
      statusBranchIcon_->setPixmap(iconPixmap(QStringLiteral("git-branch"), 14, t.textMuted, dpr));
    if (statusLocationLabel_) {
      statusLocationLabel_->setText(workspaceLocation_.isEmpty() ? QStringLiteral("Local")
                                                                 : workspaceLocation_);
      setColor(statusLocationLabel_, t.textMuted);
    }
    if (statusBranchLabel_) {
      statusBranchLabel_->setText(workspaceBranch_);
      statusBranchLabel_->setVisible(!workspaceBranch_.isEmpty());
      setColor(statusBranchLabel_, t.textMuted);
    }
    if (statusBranchIcon_) statusBranchIcon_->setVisible(!workspaceBranch_.isEmpty());
  }
  if (statusInputLabel_) {
    statusInputLabel_->setVisible(wide && !statusInputLabel_->text().isEmpty());
    setColor(statusInputLabel_, t.textMuted);
  }
  if (statusOutputLabel_) {
    statusOutputLabel_->setVisible(wide && !statusOutputLabel_->text().isEmpty());
    setColor(statusOutputLabel_, t.textMuted);
  }
  if (statusCostLabel_) {
    statusCostLabel_->setVisible(wide && !statusCostLabel_->text().isEmpty());
    setColor(statusCostLabel_, t.textMuted);
  }
  if (sessionStatsLabel_) {
    sessionStatsLabel_->setVisible(wide && !sessionStatsLabel_->text().isEmpty());
    setColor(sessionStatsLabel_, t.textMuted);
  }
  if (speedPill_) {
    // tok/s is a live-generation metric: hidden when the turn is idle.
    speedPill_->setVisible(lastStats_.live && lastStats_.liveSpeed > 0 && w >= 380);
  }
  if (usagePill_) usagePill_->setVisible(true);
}

void Composer::placePopover(QWidget *card, QWidget *anchor, bool alignRight)
{
  if (!card || !anchor) return;
  QWidget *host = window() ? window() : this;
  const QPoint at = anchor->mapTo(host, QPoint(0, 0));
  int x = alignRight ? at.x() + anchor->width() - card->width() : at.x();
  x = qBound(4, x, qMax(4, host->width() - card->width() - 4));
  int y = at.y() - card->height() - 9;
  if (y < 4) y = at.y() + anchor->height() + 9;
  y = qBound(4, y, qMax(4, host->height() - card->height() - 4));
  card->move(x, y);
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
  updateStatusRow();
  refreshPlaceholder();
}

void Composer::onAudioMicClicked()
{
  auto &service = audio::AudioService::instance();
  if (audioRecording_ || service.isDictating()) {
    if (audioRecording_) service.stopDictation();
    return;
  }
  if (!service.isModelInstalled()) {
    showAudioSetup();
    return;
  }
  beginAudioDictation();
}

void Composer::showAudioSetup()
{
  auto &service = audio::AudioService::instance();
  if (service.isDictating()) {
    if (audioRecording_) service.stopDictation();
    return;
  }
  const auto prefs = service.preferences();
  const bool installed = service.areSelectedPacksInstalled();
  const audio::TinyAsrModelManager *manager = service.modelManager();
  const bool downloading = manager->isBusy();
  const qreal progress = manager->totalBytes() > 0
      ? qBound<qreal>(0.0, qreal(manager->receivedBytes()) / qreal(manager->totalBytes()), 1.0)
      : 0.0;
  audio::AudioSetupResult result;
  if (!audio::showAudioSetupDialog(this, service.hardware(), prefs, installed, downloading,
                                   progress, &result))
    return;
  if (!result.accepted) return;
  service.setPreferences(result.preferences);
  const auto next = service.preferences();
  if (!service.areSelectedPacksInstalled())
    service.installModels(next.packIds, next.language, next.computeMode);
  updateAudioUi();
}

void Composer::beginAudioDictation()
{
  auto &service = audio::AudioService::instance();
  if (!input_ || audioRecording_) return;
  if (!service.isModelInstalled()) {
    showAudioSetup();
    return;
  }
  const QTextCursor cursor = input_->textCursor();
  const QString current = input_->toPlainText();
  const int position = qBound(0, cursor.position(), int(current.size()));
  audioPrefix_ = current.left(position);
  audioSuffix_ = current.mid(position);
  audioLiveCommitted_.clear();
  audioLivePartial_.clear();
  audioRecording_ = true;
  audioFinalReceived_ = false;
  if (audioLiveRow_) {
    if (audioLiveLabel_) {
      const QString lang = service.preferences().language;
      audioLiveLabel_->setText(
          audio::isAudioLanguageAuto(lang)
              ? QStringLiteral("Listening · Auto-detecting language…")
              : QStringLiteral("Listening · %1").arg(audio::languageDisplayName(lang)));
      QPalette palette = audioLiveLabel_->palette();
      palette.setColor(QPalette::WindowText, theme().textMuted);
      audioLiveLabel_->setPalette(palette);
    }
    audioLiveRow_->show();
  }
  if (audioWave_) audioWave_->setActive(true);
  updateAudioUi();
  service.startDictation();
}

void Composer::applyLiveAudioText()
{
  if (!input_) return;
  QString live = audioLiveCommitted_;
  if (!audioLivePartial_.isEmpty()) {
    if (!live.isEmpty() && !live.endsWith(QLatin1Char(' ')) && !live.endsWith(QLatin1Char('\n')))
      live += QLatin1Char(' ');
    live += audioLivePartial_;
  }
  QString prefix = audioPrefix_;
  if (!live.isEmpty() && !prefix.isEmpty() && !prefix.endsWith(QLatin1Char(' '))
      && !prefix.endsWith(QLatin1Char('\n')))
    prefix += QLatin1Char(' ');
  const QString result = prefix + live + audioSuffix_;
  if (result == input_->toPlainText()) return;
  input_->setPlainText(result);
  QTextCursor cursor = input_->textCursor();
  cursor.setPosition(qMin(int(result.size()), int(prefix.size() + live.size())));
  input_->setTextCursor(cursor);
  hideSlashMenu();
  grow();
  updateSend();
}

void Composer::restoreAudioBaseText()
{
  if (!input_) return;
  const QString restored = audioPrefix_ + audioSuffix_;
  if (input_->toPlainText() != restored) input_->setPlainText(restored);
  QTextCursor cursor = input_->textCursor();
  cursor.setPosition(qMin(int(restored.size()), int(audioPrefix_.size())));
  input_->setTextCursor(cursor);
  grow();
  updateSend();
}

void Composer::finishAudioUi()
{
  audioRecording_ = false;
  audioFinalReceived_ = false;
  if (audioWave_) audioWave_->setActive(false);
  if (audioLiveRow_) audioLiveRow_->hide();
  updateAudioUi();
  if (input_) input_->setFocus(Qt::OtherFocusReason);
  grow();
  updateSend();
}

void Composer::updateAudioUi()
{
  if (!mic_) return;
  auto &service = audio::AudioService::instance();
  const bool recording = audioRecording_;
  const bool busy = service.modelManager()->isBusy()
      || service.dictationState() == audio::AudioService::DictationState::Loading;
  mic_->setActive(recording);
  mic_->setBusy(busy);
  QString tip;
  if (recording) tip = QStringLiteral("Stop voice input");
  else if (service.modelManager()->isBusy()) tip = QStringLiteral("TinyASR downloading…");
  else if (service.isModelInstalled()) {
    const auto p = service.preferences();
    if (p.packIds.size() > 1)
      tip = QStringLiteral("Voice input (TinyASR · %1 packs combined)").arg(p.packIds.size());
    else
      tip = QStringLiteral("Voice input (TinyASR)");
  }
  else tip = QStringLiteral("Voice input — set up TinyASR");
  mic_->setToolTip(tip);
  mic_->setAccessibleName(tip);
  if (audioLiveLabel_) {
    QPalette palette = audioLiveLabel_->palette();
    palette.setColor(QPalette::WindowText, theme().textMuted);
    audioLiveLabel_->setPalette(palette);
  }
}

void Composer::setMode(const QString &mode)
{
  mode_ = (mode == QStringLiteral("ask") || mode == QStringLiteral("plan")
           || mode == QStringLiteral("debug"))
      ? mode
      : QStringLiteral("agent");
  if (auto *chip = static_cast<ModeChip *>(modeSwitchWidget_)) chip->setMode(mode_);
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
  auto *chip = static_cast<ModelChip *>(modelChip_);
  chip->setLabel(modelLabel_, modelConnected_);
  QString effort;
  if (!reasoningEffort_.isEmpty() && reasoningEffort_ != QStringLiteral("auto")) {
    effort = reasoningEffort_;
    effort[0] = effort[0].toUpper();
  }
  chip->setEffort(effort);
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
  if (attachments_.isEmpty() || memory::pressure() == memory::Pressure::Critical) {
    attachmentThumbs_.clear();
    attachmentThumbBytes_ = 0;
  } else {
    QSet<QString> liveContexts;
    for (const QJsonValue &value : attachments_) {
      const QString contextId = value.toObject().value(QStringLiteral("contextId")).toString();
      if (!contextId.isEmpty()) liveContexts.insert(contextId);
    }
    for (auto it = attachmentThumbs_.begin(); it != attachmentThumbs_.end();) {
      const QString contextId = it.key().section(QLatin1Char('|'), 0, 0);
      if (!liveContexts.contains(contextId)) {
        attachmentThumbBytes_ -= qint64(it.value().width()) * qint64(it.value().height()) * 4;
        it = attachmentThumbs_.erase(it);
      } else {
        ++it;
      }
    }
    if (attachmentThumbBytes_ < 0) attachmentThumbBytes_ = 0;
  }
  int row = 0;
  int col = 0;
  for (const QJsonValue &value : attachments_) {
    const QJsonObject record = value.toObject();
    const QString key = record.value(QStringLiteral("key")).toString();
    QWidget *widget = makeAttachmentWidget(record);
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
  // Path-only records carry just metadata, so 1TB PDFs/videos/images never
  // get read into memory when attached. Only small images are considered for
  // inline base64; larger ones are content-addressed into the attachment
  // store (or left path-only above the adaptive embed cap).
  QJsonObject record{{QStringLiteral("key"), path},
                     {QStringLiteral("name"), info.fileName()},
                     {QStringLiteral("path"), path},
                     {QStringLiteral("size"), double(qMax<qint64>(0, info.size()))}};
  const QString suffix = info.suffix().toLower();
  if (imageSuffix(suffix)) {
    const QString mime = imageMimeForSuffix(suffix);
    record[QStringLiteral("mime")] = mime;
    const qint64 embedLimit = memory::maxEmbeddedImageBytes();
    if (info.size() > 0 && info.size() <= embedLimit) {
      QFile file(path);
      if (file.open(QIODevice::ReadOnly)) {
        const QByteArray data = file.read(embedLimit + 1);
        if (data.size() <= embedLimit) {
          constexpr qint64 kInlineLimit = 512 * 1024;
          const bool keepInline = data.size() <= kInlineLimit
              && memory::pressure() == memory::Pressure::Normal;
          if (!keepInline) {
            const QString stored = attachments::storeBytes(data, info.fileName(), mime);
            if (!stored.isEmpty()) {
              record[QStringLiteral("path")] = stored;
              record[QStringLiteral("mime")] = mime;
              record[QStringLiteral("size")] = double(data.size());
            } else {
              record[QStringLiteral("dataUrl")] =
                  QStringLiteral("data:") + mime + QStringLiteral(";base64,")
                  + QString::fromLatin1(data.toBase64());
            }
          } else {
            record[QStringLiteral("dataUrl")] =
                QStringLiteral("data:") + mime + QStringLiteral(";base64,")
                + QString::fromLatin1(data.toBase64());
          }
        }
      }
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
    // Bound clipboard images before PNG encoding/base64: an extreme pasted
    // screenshot is downscaled to the memory-aware dimension and, when still
    // large, stored on disk instead of bloating conversation JSON.
    QImage bounded = image;
    const int maxDim = memory::maxPastedImageDimension();
    if (qMax(image.width(), image.height()) > maxDim
        || qint64(image.width()) * qint64(image.height()) > memory::maxDecodePixels()) {
      bounded = image.scaled(maxDim, maxDim, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!bounded.save(&buffer, "PNG") || png.isEmpty()) return false;
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    const QString name = QStringLiteral("pasted-image-%1.png").arg(stamp);
    QJsonObject record{{QStringLiteral("key"), QStringLiteral("paste-") + stamp},
                       {QStringLiteral("name"), name},
                       {QStringLiteral("mime"), QStringLiteral("image/png")},
                       {QStringLiteral("size"), double(png.size())}};
    const qint64 inlineLimit = qMin<qint64>(512 * 1024, memory::maxEmbeddedImageBytes());
    if (png.size() <= inlineLimit && memory::pressure() == memory::Pressure::Normal) {
      record[QStringLiteral("dataUrl")] =
          QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
    } else {
      const QString stored = attachments::storeBytes(png, name, QStringLiteral("image/png"));
      if (!stored.isEmpty()) {
        record[QStringLiteral("path")] = stored;
      } else if (png.size() <= memory::maxEmbeddedImageBytes()) {
        record[QStringLiteral("dataUrl")] =
            QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
      }
    }
    addRecord(record);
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
    dragOver_ = true;
    event->acceptProposedAction();
    update();
    return;
  }
  QWidget::dragEnterEvent(event);
}

void Composer::dragLeaveEvent(QDragLeaveEvent *event)
{
  dragOver_ = false;
  update();
  QWidget::dragLeaveEvent(event);
}

void Composer::dropEvent(QDropEvent *event)
{
  dragOver_ = false;
  update();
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
  access->refreshContent();
}

void Composer::setModelOptions(const QStringList &models)
{
  modelOptions_ = models;
}

void Composer::setFavourites(const QStringList &favourites)
{
  if (favourites_ == favourites) return;
  favourites_ = favourites;
  if (catalog_) catalog_->setFavorites(favourites);
  if (picker_) picker_->setFavourites(favourites);
}

void Composer::setWorkspaceInfo(const QString &location, const QString &branch)
{
  workspaceLocation_ = location.isEmpty() ? QStringLiteral("Local") : location;
  workspaceBranch_ = branch;
  updateStatusRow();
}

void Composer::setStatusRowVisible(bool visible)
{
  statusRowVisible_ = visible;
  if (statusRow_) {
    statusRow_->setVisible(visible);
    updateGeometry();
  }
  updateStatusRow();
  update();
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
  d.favorites = favourites_;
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
  // deepseek-v4.1-flash free models are picked by display name but catalogued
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
  // upstream id — the authoritative list for deepseek-v4.1-flash free models when the
  // models.dev catalog has no entry under the display name. Do not leak
  // endpoint-reported efforts into other engines (e.g. opencode CLI).
  if (engine == QStringLiteral("website")) {
    if (endpointEfforts_.contains(lookupModel)) return endpointEfforts_.value(lookupModel);
    if (endpointEfforts_.contains(tail)) return endpointEfforts_.value(tail);
    if (endpointEfforts_.contains(model)) return endpointEfforts_.value(model);
  }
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

// composer.js updateStats: speed pill, token totals, cost, context ring and
// session total in the 40px status row.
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
  const qint64 input = qint64(totals.value(QStringLiteral("inputTokens")).toDouble());
  const qint64 output = qint64(totals.value(QStringLiteral("outputTokens")).toDouble());
  const double speed = stats.live ? stats.liveSpeed : 0.0;
  const qint64 usageTotal = (stats.live && stats.liveTokens > 0) ? stats.liveTokens : total;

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
    layout->insertWidget(0, speedPill_);
  }
  speedPill_->setVisible(stats.live && speed > 0);
  if (speed > 0) {
    auto *pill = static_cast<StatPillButton *>(speedPill_);
    pill->setText((stats.liveSpeedEstimated ? QStringLiteral("~") : QString())
                  + QString::number(speed, 'f', 1) + QStringLiteral(" tok/s"));
    pill->setLiveDot(stats.live);
  }

  if (!usagePill_) {
    usagePill_ = new UsageRingButton(statsHost_);
    connect(usagePill_, &QAbstractButton::clicked, this, [this] { showUsagePanel(); });
    layout->addWidget(usagePill_);
  }
  auto *ring = static_cast<UsageRingButton *>(usagePill_);
  const bool knownContext = stats.hasContext && stats.contextLimit > 0;
  const int percent = knownContext
      ? int(qBound<qint64>(qint64(0), stats.contextUsed * 100 / qMax<qint64>(1, stats.contextLimit), qint64(100)))
      : 0;
  ring->setKnown(knownContext);
  ring->setPercent(percent);
  ring->setEstimated(stats.contextEstimated);
  usagePill_->setVisible(true);

  const bool showTokens = input > 0 || output > 0 || stats.live;
  if (statusInputLabel_) {
    statusInputLabel_->setText(showTokens
                                   ? QStringLiteral("↑ ")
                                         + (stats.inputEstimated ? QStringLiteral("~") : QString())
                                         + formatTokens(input)
                                   : QString());
  }
  if (statusOutputLabel_) {
    statusOutputLabel_->setText(showTokens
                                    ? QStringLiteral("↓ ")
                                          + (stats.outputEstimated ? QStringLiteral("~") : QString())
                                          + formatTokens(output)
                                    : QString());
  }
  if (statusCostLabel_) {
    statusCostLabel_->setText(showTokens
                                  ? (stats.hasSessionCost ? formatUsd(stats.sessionCost)
                                                          : QStringLiteral("\u2014"))
                                  : QString());
  }

  const bool showSession = stats.sessionTokens > 0 && stats.sessionTokens != usageTotal;
  if (sessionStatsLabel_) {
    sessionStatsLabel_->setText(showSession
                                    ? QStringLiteral("%1 this session").arg(formatTokens(stats.sessionTokens))
                                    : QString());
    sessionStatsLabel_->setVisible(showSession);
  }
  updateResponsiveLayout();
}

void Composer::showUsagePanel()
{
  if (!usagePill_) return;
  if (statPopover_) {
    hidePopovers();
    return;
  }
  auto *card = new PopoverCard(window() ? window() : this);
  card->setObjectName(QStringLiteral("usagePopover"));
  statPopover_ = card;
  card->setFixedWidth(320);
  auto *layout = new QVBoxLayout(card);
  layout->setContentsMargins(1, 1, 1, 1);
  layout->setSpacing(0);
  auto *body = new UsagePanelBody(lastStats_, [this] {
    hidePopovers();
    emit compressRequested();
  }, card);
  layout->addWidget(body);
  card->setFixedSize(320, body->height() + 2);
  placePopover(card, usagePill_, true);
  card->show();
  card->raise();
}

void Composer::trackPopover(QWidget *card)
{
  if (QWidget *top = window()) top->installEventFilter(this);
  Q_UNUSED(card);
}

void Composer::hidePopovers()
{
  if (picker_) picker_->close();
  if (auto *chip = static_cast<ModelChip *>(modelChip_)) chip->setOpen(false);
  if (auto *chip = static_cast<AccessChip *>(accessChip_)) chip->setOpen(false);
  if (auto *chip = static_cast<ModeChip *>(modeSwitchWidget_)) chip->setOpen(false);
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
  dismiss(modePopover_);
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
  if (watched == input_) {
    if (event->type() == QEvent::FocusIn) {
      focusTransition_.setTarget(1.0, this);
      update();
    } else if (event->type() == QEvent::FocusOut) {
      focusTransition_.setTarget(0.0, this);
      update();
    }
    return QWidget::eventFilter(watched, event);
  }
  QWidget *open = accessPopover_ ? accessPopover_
      : modePopover_              ? modePopover_
                                  : statPopover_;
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
      const bool onChip =
          (accessChip_ && QRect(accessChip_->mapToGlobal(QPoint(0, 0)), accessChip_->size()).contains(globalPress))
          || (modelChip_ && QRect(modelChip_->mapToGlobal(QPoint(0, 0)), modelChip_->size()).contains(globalPress))
          || (modeSwitchWidget_
              && QRect(modeSwitchWidget_->mapToGlobal(QPoint(0, 0)), modeSwitchWidget_->size()).contains(globalPress));
      if (!popRect.contains(globalPress) && !onChip) hidePopovers();
    }
  }
  return QWidget::eventFilter(watched, event);
}

void Composer::showModeMenu()
{
  if (!modeSwitchWidget_) return;
  if (modePopover_) {
    hidePopovers();
    return;
  }
  auto *card = new PopoverCard(window() ? window() : this);
  card->setObjectName(QStringLiteral("modePopover"));
  modePopover_ = card;
  trackPopover(card);
  card->setFixedWidth(176);
  auto *layout = new QVBoxLayout(card);
  layout->setContentsMargins(4, 4, 4, 4);
  layout->setSpacing(0);
  const Theme &t = theme();
  struct ModeRowDef {
    QString id;
    QString label;
    QString icon;
    QColor tint;
  };
  const QVector<ModeRowDef> rows{
      {QStringLiteral("agent"), QStringLiteral("Code"), QStringLiteral("hammer"), t.violetHover},
      {QStringLiteral("plan"), QStringLiteral("Plan"), QStringLiteral("plan"), t.modePlan},
      {QStringLiteral("ask"), QStringLiteral("Ask"), QStringLiteral("ask"), t.modeAsk},
      {QStringLiteral("debug"), QStringLiteral("Debug"), QStringLiteral("bug"), t.modeDebug},
  };
  for (const ModeRowDef &rowDef : rows) {
    auto *row = new ModeMenuRow(rowDef.icon, rowDef.tint, rowDef.label, mode_ == rowDef.id, card);
    row->setObjectName(QStringLiteral("modeRow_") + rowDef.id);
    connect(row, &QAbstractButton::clicked, this, [this, id = rowDef.id] {
      setMode(id);
      emit modeChanged(mode_);
      hidePopovers();
    });
    layout->addWidget(row);
  }
  if (auto *chip = static_cast<ModeChip *>(modeSwitchWidget_)) chip->setOpen(true);
  card->adjustSize();
  placePopover(card, modeSwitchWidget_, false);
  card->show();
  card->raise();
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
  if (auto *chip = static_cast<AccessChip *>(accessChip_)) chip->setOpen(true);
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
      if (!glassConfirmAck(window() ? window() : this,
                           QStringLiteral("Enable Full access?"),
                           QStringLiteral("Full access lets the agent read, edit and run commands "
                                          "without stopping for confirmation. Only use it when you "
                                          "trust the current task."),
                           QStringLiteral("I understand the risks and want to continue"),
                           QStringLiteral("Enable Full access"), true)) {
        return;
      }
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
    custom->setFont(uiFont(10));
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
    detail->setFont(uiFont(10));
    QPalette detailPalette;
    detailPalette.setColor(QPalette::WindowText, theme().textMuted);
    detail->setPalette(detailPalette);
    copyLayout->addWidget(name);
    copyLayout->addWidget(detail);
    auto *toggle = new ToggleSwitch(widget);
    toggle->setObjectName(QStringLiteral("accessGate_") + label);
    toggle->setAccessibleName(label);
    toggle->setToolTip(hintText);
    toggle->setCheckedInstant(checked);
    QObject::connect(toggle, &QAbstractButton::toggled, card, [changed](bool value) { changed(value); });
    widgetLayout->addWidget(copy, 1);
    widgetLayout->addWidget(toggle, 0, Qt::AlignVCenter);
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
  separator->setAutoFillBackground(!backdrop::active());
  QPalette linePalette = separator->palette();
  linePalette.setColor(QPalette::Window, theme().borderTertiary);
  separator->setPalette(linePalette);
  separator->setVisible(!backdrop::active());
  layout->addWidget(separator);

  auto *manage = new PopoverActionRow(QStringLiteral("sliders"),
                                      QStringLiteral("All settings…"), true, card);
  manage->setObjectName(QStringLiteral("accessAllSettings"));
  connect(manage, &QAbstractButton::clicked, this, [this] {
    if (accessPopover_) { accessPopover_->deleteLater(); accessPopover_ = nullptr; }
    if (auto *chip = static_cast<AccessChip *>(accessChip_)) chip->setOpen(false);
    emit settingsRequested();
  });
  layout->addWidget(manage);

  card->adjustSize();
  placePopover(card, accessChip_, true);
  card->show();
  card->raise();
}

// composer.js openModel: recent models for this endpoint plus a reasoning
// level. Choosing a row switches the model for the next request.
namespace {

// .mp-row / .mp-level painted row button (hover + active washes).
class PickerRowButton : public HoverButton {
public:
  explicit PickerRowButton(QWidget *parent = nullptr) : HoverButton(parent)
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
    const qreal hot = isEnabled() ? hoverT() : 0.0;
    if (activeRow || hot > 0.01) {
      QPainter painter(this);
      painter.setRenderHint(QPainter::Antialiasing, true);
      painter.save();
      painter.setOpacity(activeRow ? 1.0 : hot);
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(activeRow ? (t.dark ? t.fillSecondary : t.bgActive) : t.bgHover);
        painter.drawRoundedRect(rect(), 6, 6);
      }
      painter.restore();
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

// Single-line label that elides with an ellipsis instead of clipping.
class ElidedPickerLabel : public QLabel {
public:
  ElidedPickerLabel(const QString &text, QWidget *parent = nullptr) : QLabel(text, parent)
  {
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setFont(font());
    painter.setPen(palette().color(QPalette::WindowText));
    const QString shown = fontMetrics().elidedText(text(), Qt::ElideRight, width());
    painter.drawText(rect(), Qt::AlignVCenter | Qt::AlignLeft, shown);
  }
};

// 44px picker rail tab: 36px hit area, violetSoft active wash, violet icon.
class PickerRailButton : public HoverButton {
public:
  PickerRailButton(const QString &iconName, const QString &brandName, const QString &label,
                   QWidget *parent = nullptr)
      : HoverButton(parent), icon_(iconName), brand_(brandName)
  {
    setCheckable(true);
    setFixedSize(36, 36);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setToolTip(label);
    setAccessibleName(label);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const qreal hot = qMax(hoverT(), isChecked() ? 1.0 : 0.0);
    if (hot > 0.01) {
      painter.save();
      painter.setOpacity(hot);
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(isChecked() ? t.violetSoft : t.bgHover);
        painter.drawRoundedRect(QRectF(rect()), 7, 7);
      }
      painter.restore();
    }
    const QColor color = isChecked() ? t.violetHover
                                     : mixColor(t.textSecondary, t.textPrimary, hoverT());
    const QRectF iconRect(9, 9, 18, 18);
    if (!brand_.isEmpty()) {
      const qreal dpr = devicePixelRatioF() > 0 ? devicePixelRatioF() : 1.0;
      const QPixmap pix = brandIconPixmap(brand_, 18, dpr, color);
      if (!pix.isNull())
        painter.drawPixmap(iconRect, pix, QRectF(pix.rect()));
    } else {
      paintIcon(painter, icon_, iconRect, color, 1.5);
    }
    if (keyboardFocus_) {
      painter.setPen(QPen(t.violetFocus, 1.25));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 7, 7);
    }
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
  QString icon_;
  QString brand_;
  bool keyboardFocus_ = false;
};

// Search row: fixed 43px with a 1px bottom rule inset from the edges.
class PickerSearchRow : public QWidget {
public:
  explicit PickerSearchRow(QWidget *parent = nullptr) : QWidget(parent)
  {
    repaintOnThemeChange(this);
  }
protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setPen(Qt::NoPen);
    painter.setBrush(theme().borderTertiary);
    painter.drawRect(QRectF(7, height() - 1, width() - 14, 1));
  }
};

// 24px star toggle on a model row: filled violet when favourited.
class PickerStarButton : public HoverButton {
public:
  PickerStarButton(bool favorite, QWidget *parent = nullptr)
      : HoverButton(parent), favorite_(favorite)
  {
    setFixedSize(24, 24);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(favorite ? QStringLiteral("Remove from favourites")
                               : QStringLiteral("Add to favourites"));
    setToolTip(favorite ? QStringLiteral("Remove from favourites")
                        : QStringLiteral("Add to favourites"));
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    if (hoverT() > 0.01) {
      painter.save();
      painter.setOpacity(hoverT());
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(t.bgHover);
        painter.drawRoundedRect(QRectF(rect()), 6, 6);
      }
      painter.restore();
    }
    const QColor color = favorite_ ? t.violetHover
                                   : mixColor(t.textTertiary, t.textPrimary, hoverT());
    paintIcon(painter, favorite_ ? QStringLiteral("star-filled") : QStringLiteral("star"),
              QRectF(5, 5, 14, 14), color, 1.3);
    if (keyboardFocus_) {
      painter.setPen(QPen(t.violetFocus, 1.25));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 6, 6);
    }
  }
  void enterEvent(QEnterEvent *) override { update(); }
  void leaveEvent(QEvent *) override { update(); }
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
  bool favorite_ = false;
  bool keyboardFocus_ = false;
};

// 50px model row: name (13.4px elided) over a muted provider line, with an
// info button (full id tooltip) and a favourite star. Selected rows get
// bgActive plus a violet left bar.
class PickerModelRow : public HoverButton {
public:
  PickerModelRow(const QString &providerLabel, const QString &model, const QString &fullId,
                 bool selected, bool favorite, bool current, QWidget *parent = nullptr)
      : HoverButton(parent), selected_(selected)
  {
    setFixedHeight(50);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setToolTip(fullId);
    setAccessibleName(model);
    repaintOnThemeChange(this);

    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(8, 5, 6, 5);
    outer->setSpacing(3);
    auto *textCol = new QVBoxLayout;
    textCol->setContentsMargins(0, 0, 0, 0);
    textCol->setSpacing(0);
    const Theme &t = theme();
    auto *name = new ElidedPickerLabel(model, this);
    name->setFont(uiFont(13.4));
    {
      QPalette pal;
      pal.setColor(QPalette::WindowText, selected ? t.textPrimary : t.textSecondary);
      name->setPalette(pal);
    }
    name->setFixedHeight(21);
    textCol->addWidget(name);
    auto *provider = new ElidedPickerLabel(providerLabel, this);
    provider->setFont(uiFont(12));
    {
      QPalette pal;
      pal.setColor(QPalette::WindowText, t.textMuted);
      provider->setPalette(pal);
    }
    provider->setFixedHeight(17);
    textCol->addWidget(provider);
    outer->addLayout(textCol, 1);

    if (current) {
      auto *currentLabel = pickerLabel(QStringLiteral("current"), 9, t.violetHover, this, QFont::Bold);
      outer->addWidget(currentLabel, 0, Qt::AlignVCenter);
    }

    auto *info = new IconButton(QStringLiteral("info"), 13, this);
    info->setObjectName(QStringLiteral("modelInfoButton"));
    info->setFixedSize(24, 24);
    info->setRadius(6);
    info->setToolTip(fullId);
    info->setAccessibleName(QStringLiteral("Model info"));
    connect(info, &QAbstractButton::clicked, this, [info, fullId] {
      QToolTip::showText(info->mapToGlobal(QPoint(0, info->height())), fullId, info);
    });
    outer->addWidget(info, 0, Qt::AlignVCenter);

    star_ = new PickerStarButton(favorite, this);
    star_->setObjectName(QStringLiteral("modelFavouriteButton"));
    star_->setProperty("modelKey", fullId);
    outer->addWidget(star_, 0, Qt::AlignVCenter);
  }

  QAbstractButton *starButton() const { return star_; }

  void connectStar(std::function<void()> handler)
  {
    connect(star_, &QAbstractButton::clicked, this, [handler = std::move(handler)] {
      if (handler) handler();
    });
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const qreal hot = qMax(hoverT(), selected_ ? 1.0 : 0.0);
    if (hot > 0.01) {
      painter.save();
      painter.setOpacity(hot);
      if (!backdrop::surface(this, painter, QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7,
                             backdrop::Level::Control)) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(selected_ ? t.bgActive : t.bgHover);
        painter.drawRoundedRect(QRectF(rect()), 7, 7);
      }
      painter.restore();
    }
    if (selected_) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(t.violet);
      painter.drawRoundedRect(QRectF(0, 12, 3, height() - 24), 1.5, 1.5);
    }
    if (keyboardFocus_) {
      painter.setPen(QPen(t.violetFocus, 1.25));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 7, 7);
    }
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
  bool selected_ = false;
  bool keyboardFocus_ = false;
  QAbstractButton *star_ = nullptr;
};

// Compact effort pill in the picker footer. Always a QAbstractButton with
// a QLabel child carrying the level name (tests rely on both).
class EffortPillButton : public HoverButton {
public:
  EffortPillButton(const QString &text, bool selected, QWidget *parent = nullptr)
      : HoverButton(parent), text_(text), selected_(selected)
  {
    setFixedHeight(26);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAccessibleName(text);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(7, 0, 7, 0);
    layout->setSpacing(0);
    auto *label = new QLabel(text, this);
    label->setFont(uiFont(12, selected ? QFont::Medium : QFont::Normal));
    label->setAlignment(Qt::AlignCenter);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    QPalette pal;
    pal.setColor(QPalette::WindowText, selected ? theme().violetHover : theme().textSecondary);
    label->setPalette(pal);
    layout->addWidget(label);
    repaintOnThemeChange(this);
  }

  QSize sizeHint() const override
  {
    return QSize(QFontMetrics(uiFont(12, selected_ ? QFont::Medium : QFont::Normal))
                         .horizontalAdvance(text_) + 14,
                 26);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (!backdrop::surface(this, painter, r, 8, backdrop::Level::Control)) {
      painter.setPen(QPen(selected_ ? t.violet : mixColor(t.borderTertiary, t.borderStrong, hoverT()), 1));
      painter.setBrush(selected_ ? t.violetSoft : mixColor(Qt::transparent, t.bgActive, hoverT()));
      painter.drawRoundedRect(r, 8, 8);
    }
    if (keyboardFocus_) {
      painter.setPen(QPen(t.violetFocus, 1.25));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(r.adjusted(0.75, 0.75, -0.75, -0.75), 8, 8);
    }
  }
  void enterEvent(QEnterEvent *) override { update(); }
  void leaveEvent(QEvent *) override { update(); }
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
  QString text_;
  bool selected_ = false;
  bool keyboardFocus_ = false;
};

} // namespace

// composer.js openModel: 44px rail (favourites / all / providers), 43px
// search row, 50px model rows with info + favourite star, and an Effort
// pill footer. Card is 416px wide; chat uses wantedHeight 333.
void Composer::showModelPopover()
{
  if (!modelChip_) return;
  if (!picker_) {
    if (catalog_) {
      ModelPickerOptions chat;
      chat.shortcuts = true;
      chat.compact = false;
      chat.autoPosition = true;
      chat.wantedHeight = 333;
      chat.showComposerFooterText = true;
      chat.showReasoningHelp = true;
      picker_ = createModelPicker(modelChip_, catalog_, chat);
    } else {
      picker_ = new ModelPicker(window() ? window() : this);
      picker_->setDataSource([this] { return pickerData(); });
      ModelPickerOptions chat;
      chat.wantedHeight = 333;
      picker_->setOptions(chat);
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
    picker_->onFavouritesChanged = [this](const QStringList &favourites) {
      favourites_ = favourites;
      if (catalog_) catalog_->setFavorites(favourites);
      // The picker already holds this list when it is the source of the
      // change; refresh only when the picker is not the open editor.
      if (picker_ && !picker_->isOpen()) picker_->setFavourites(favourites);
      emit favouritesChanged(favourites);
    };
    picker_->onModelSettingsRequested = [this] {
      hidePopovers();
      emit modelSettingsRequested();
    };
    picker_->onPickerOpened = [this] { emit modelPickerOpened(); };
    picker_->onClosed = [this] {
      if (auto *chip = static_cast<ModelChip *>(modelChip_)) chip->setOpen(false);
    };
  }
  if (picker_->isOpen()) {
    picker_->close();
  } else {
    auto *chip = static_cast<ModelChip *>(modelChip_);
    if (chip) chip->setOpen(true);
    picker_->setFavourites(favourites_);
    picker_->open(modelChip_);
    if (chip && !picker_->isOpen()) chip->setOpen(false);
  }
}

void ModelPicker::open(QWidget *anchor)
{
  if (!anchor) return;
  anchor_ = anchor;
  syncData();
  pickerSelected_ = currentKey();
  shortcutsEnabled_ = options_.shortcuts;
  pickerFilter_ = QStringLiteral("all");
  pendingEffortPick_ = false;
  if (card_) {
    card_->hide();
    card_->deleteLater();
    card_ = nullptr;
  }
  if (onPickerOpened) onPickerOpened();
  auto *card = new PopoverCard(window() ? window() : this);
  card_ = card;
  // Application-level so clicks on any child widget (chat, sidebar, composer)
  // outside the card dismiss the picker, not only presses on the top window.
  if (auto *app = QCoreApplication::instance()) app->installEventFilter(this);

  constexpr int footerHeight = 44;
  card->setFixedWidth(416);
  card->setFixedHeight(options_.wantedHeight > 0 ? options_.wantedHeight : 333);
  card->decorate = [](QPainter &painter, const QRectF &r) {
    const Theme &t = theme();
    painter.setPen(Qt::NoPen);
    if (backdrop::active()) {
      painter.setBrush(QColor(255, 255, 255, 14));
      painter.drawRect(QRectF(r.left(), r.top(), 44, r.height() - footerHeight));
      painter.setBrush(QColor(255, 255, 255, 18));
      painter.drawRect(QRectF(r.left(), r.bottom() - footerHeight, r.width(), footerHeight));
      return;
    }
    painter.setBrush(t.bgInset);
    painter.drawRect(QRectF(r.left(), r.top(), 44, r.height() - footerHeight));
    painter.setBrush(t.bgSubtle);
    painter.drawRect(QRectF(r.left(), r.bottom() - footerHeight, r.width(), footerHeight));
    painter.setBrush(t.borderTertiary);
    painter.drawRect(QRectF(r.left(), r.bottom() - footerHeight, r.width(), 1));
  };

  auto *root = new QVBoxLayout(card);
  root->setContentsMargins(1, 1, 1, 1);
  root->setSpacing(0);

  auto *bodyRow = new QWidget(card);
  auto *bodyLayout = new QHBoxLayout(bodyRow);
  bodyLayout->setContentsMargins(0, 0, 0, 0);
  bodyLayout->setSpacing(0);
  root->addWidget(bodyRow, 1);

  // 44px rail: favourites, all, then the provider filters.
  auto *rail = new QWidget(bodyRow);
  rail->setFixedWidth(44);
  rail->setAttribute(Qt::WA_TranslucentBackground);
  auto *railLayout = new QVBoxLayout(rail);
  railLayout->setContentsMargins(4, 4, 4, 0);
  railLayout->setSpacing(6);
  struct RailEntry { QString id; QString icon; QString brand; QString label; };
  const QVector<RailEntry> railEntries{
      {QStringLiteral("favourites"), QStringLiteral("star"), QString(), QStringLiteral("Favourites")},
      {QStringLiteral("all"), QStringLiteral("grid"), QString(), QStringLiteral("All models")},
      {QStringLiteral("endpoint"), QStringLiteral("server"), QString(), QStringLiteral("Custom Endpoint")},
      {QStringLiteral("claude"), QStringLiteral("claude"), QStringLiteral("claude"), QStringLiteral("Claude Agent")},
      {QStringLiteral("opencode"), QStringLiteral("opencode"), QStringLiteral("opencode"), QStringLiteral("OpenCode")},
      {QStringLiteral("antigravity"), QStringLiteral("antigravity"), QStringLiteral("antigravity"), QStringLiteral("Antigravity")},
  };
  QHash<QString, PickerRailButton *> railButtons;
  for (const RailEntry &entry : railEntries) {
    auto *button = new PickerRailButton(entry.icon, entry.brand, entry.label, rail);
    button->setObjectName(QStringLiteral("pickerRail_") + entry.id);
    button->setChecked(entry.id == pickerFilter_);
    railButtons.insert(entry.id, button);
    railLayout->addWidget(button, 0, Qt::AlignHCenter);
  }
  railLayout->addStretch(1);
  bodyLayout->addWidget(rail);

  // Main column: 43px search row with bottom line, then the scrolling list.
  auto *mainCol = new QWidget(bodyRow);
  auto *mainLayout = new QVBoxLayout(mainCol);
  mainLayout->setContentsMargins(0, 0, 0, 0);
  mainLayout->setSpacing(0);
  auto *searchRow = new PickerSearchRow(mainCol);
  searchRow->setFixedHeight(43);
  auto *searchLayout = new QHBoxLayout(searchRow);
  searchLayout->setContentsMargins(12, 0, 12, 1);
  searchLayout->setSpacing(8);
  auto *searchIcon = new QLabel(searchRow);
  searchIcon->setPixmap(iconPixmap(QStringLiteral("search"), 14, theme().textTertiary, devicePixelRatioF()));
  searchIcon->setFixedSize(16, 16);
  searchLayout->addWidget(searchIcon);
  auto *search = new QLineEdit(searchRow);
  pickerSearch_ = search;
  search->setFrame(false);
  search->setFont(uiFont(13.5));
  search->setPlaceholderText(QStringLiteral("Search models"));
  search->installEventFilter(this);
  {
    QPalette searchPalette = search->palette();
    searchPalette.setColor(QPalette::Base, Qt::transparent);
    searchPalette.setColor(QPalette::Window, Qt::transparent);
    searchPalette.setColor(QPalette::Text, theme().textPrimary);
    searchPalette.setColor(QPalette::PlaceholderText, theme().textMuted);
    searchPalette.setColor(QPalette::Highlight, theme().violet);
    searchPalette.setColor(QPalette::HighlightedText, theme().selectionFg);
    search->setPalette(searchPalette);
  }
  searchLayout->addWidget(search, 1);
  auto *filterIcon = new QLabel(searchRow);
  filterIcon->setPixmap(iconPixmap(QStringLiteral("filter"), 16, theme().textTertiary, devicePixelRatioF()));
  filterIcon->setFixedSize(18, 18);
  searchLayout->addWidget(filterIcon);
  mainLayout->addWidget(searchRow);

  auto *listScroll = new QScrollArea(mainCol);
  listScroll->setFrameShape(QFrame::NoFrame);
  listScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  listScroll->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  listScroll->setWidgetResizable(true);
  {
    QPalette scrollPalette = listScroll->palette();
    scrollPalette.setColor(QPalette::Window, Qt::transparent);
    scrollPalette.setColor(QPalette::Base, Qt::transparent);
    listScroll->setPalette(scrollPalette);
    listScroll->viewport()->setAutoFillBackground(false);
  }
  auto *listHost = new QWidget;
  listHost->setAutoFillBackground(false);
  auto *listLayout = new QVBoxLayout(listHost);
  listLayout->setContentsMargins(3, 8, 2, 0);
  listLayout->setSpacing(0);
  listLayout->addStretch(1);
  listScroll->setWidget(listHost);
  listHost->setAutoFillBackground(false);
  mainLayout->addWidget(listScroll, 1);
  bodyLayout->addWidget(mainCol, 1);

  // Footer: "Effort" + provider-reported pills + model settings.
  auto *foot = new QWidget(card);
  foot->setFixedHeight(footerHeight);
  foot->setAttribute(Qt::WA_TranslucentBackground);
  auto *footLayout = new QHBoxLayout(foot);
  footLayout->setContentsMargins(11, 8, 11, 8);
  footLayout->setSpacing(6);
  auto *effortLabel = new QLabel(QStringLiteral("Effort"), foot);
  effortLabel->setFont(uiFont(12));
  effortLabel->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
  effortLabel->setFixedHeight(26);
  {
    QPalette effortPalette;
    effortPalette.setColor(QPalette::WindowText, theme().textMuted);
    effortLabel->setPalette(effortPalette);
  }
  footLayout->addWidget(effortLabel);
  auto *effortsHost = new QWidget(foot);
  auto *effortsLayout = new QHBoxLayout(effortsHost);
  effortsLayout->setContentsMargins(0, 0, 0, 0);
  effortsLayout->setSpacing(3);
  footLayout->addWidget(effortsHost);
  footLayout->addStretch(1);
  auto *manage = new IconButton(QStringLiteral("sliders"), 14, foot);
  manage->setObjectName(QStringLiteral("modelSettingsButton"));
  manage->setFixedSize(24, 24);
  manage->setRadius(6);
  manage->setToolTip(QStringLiteral("Model settings"));
  manage->setAccessibleName(QStringLiteral("Model settings"));
  connect(manage, &QAbstractButton::clicked, this, [this] {
    close();
    if (onModelSettingsRequested) onModelSettingsRequested();
  });
  footLayout->addWidget(manage, 0, Qt::AlignVCenter);
  root->addWidget(foot);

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
    groups.append({QStringLiteral("website"), houseGroupLabel(), QString(), websiteModels_});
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
    QString antigravityNote = detectedNotes_.value(QStringLiteral("antigravity"));
    if (antigravityModels.isEmpty() && antigravityNote.isEmpty())
      antigravityNote = QStringLiteral("The Antigravity CLI was not detected on this machine.");
    groups.append({QStringLiteral("antigravity"), QStringLiteral("Antigravity"),
                   antigravityModels.isEmpty() ? antigravityNote : QString(), antigravityModels});
    return groups;
  };

  auto renderList = std::make_shared<std::function<void()>>();
  auto renderReasoning = std::make_shared<std::function<void()>>();

  *renderList = [this, card, listLayout, listHost, search, buildGroups, effortsHost,
                 renderListW = std::weak_ptr<std::function<void()>>(renderList),
                 renderReasoningW = std::weak_ptr<std::function<void()>>(renderReasoning)]() mutable {
    auto renderList = renderListW.lock();
    auto renderReasoning = renderReasoningW.lock();
    if (!renderList || !renderReasoning) return;
    // Bulk rebuild: with up to ~300 model rows, per-insert layout
    // activation + painting dominated picker-open time. Disable the layout
    // and painting for the whole rebuild; re-enabling the layout performs a
    // single activation (and shows the new rows).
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
    const bool favouritesOnly = pickerFilter_ == QStringLiteral("favourites");
    int index = 0;
    bool anyVisible = false;
    for (const Group &group : groups) {
      if (!favouritesOnly && pickerFilter_ != QStringLiteral("all") && group.id != pickerFilter_)
        continue;
      QStringList visible;
      for (const QString &model : group.models) {
        if (favouritesOnly && !favourites_.contains(group.id + QLatin1Char('/') + model))
          continue;
        if (term.isEmpty() || (group.id + QLatin1Char(':') + model).toLower().contains(term)
            || model.toLower().contains(term)) {
          visible.append(model);
        }
      }
      if (visible.isEmpty()) {
        if (favouritesOnly) continue;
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
        const QString selectKey = group.id + QLatin1Char(':') + model;
        const QString favKey = group.id + QLatin1Char('/') + model;
        auto *row = new PickerModelRow(group.label, model, favKey, selectKey == chosen,
                                       favourites_.contains(favKey), selectKey == current,
                                       listHost);
        ++index;
        pickerRows_.append({group.id, model});
        connect(row, &QAbstractButton::clicked, this,
                [this, group, model, selectKey, renderList, renderReasoning, effortsHost] {
                  // Stay open: the effort pills below the list are the next
                  // choice. When the model exposes effort options, require an
                  // explicit pick (including Auto) before the picker closes.
                  pickerSelected_ = selectKey;
                  if (onModelSelected) onModelSelected(group.id, model);
                  if (reasoningEffort_ != QStringLiteral("auto") && effortsCatalogLoaded_
                      && !effortsFor(pickerSelected_).contains(reasoningEffort_)) {
                    reasoningEffort_ = QStringLiteral("auto");
                    if (onReasoningChanged) onReasoningChanged(reasoningEffort_);
                  }
                  pendingEffortPick_ = !effortsFor(pickerSelected_).isEmpty();
                  (*renderList)();
                  (*renderReasoning)();
                  if (pendingEffortPick_) {
                    if (auto *host = effortsHost) {
                      for (QObject *child : host->children()) {
                        auto *pill = qobject_cast<QAbstractButton *>(child);
                        if (pill && pill->property("effortLevel").isValid()) {
                          pill->setFocus(Qt::OtherFocusReason);
                          break;
                        }
                      }
                    }
                  } else {
                    // Nothing else to choose: the click picked the model.
                    close();
                  }
                });
        const QPointer<QWidget> cardGuard(card);
        const std::weak_ptr<std::function<void()>> weakList(renderList);
        row->connectStar([this, favKey, cardGuard, weakList] {
          if (favourites_.contains(favKey)) favourites_.removeAll(favKey);
          else favourites_.append(favKey);
          if (onFavouritesChanged) onFavouritesChanged(favourites_);
          if (!cardGuard) return;
          QMetaObject::invokeMethod(cardGuard.data(), [weakList] {
            if (auto again = weakList.lock()) (*again)();
          }, Qt::QueuedConnection);
        });
        listLayout->insertWidget(listLayout->count() - 1, row);
      }
    }
    if (!anyVisible) {
      const bool favouritesOnly = pickerFilter_ == QStringLiteral("favourites");
      const QString message = (favouritesOnly && favourites_.isEmpty() && term.isEmpty())
          ? QStringLiteral("Star a model to see it here") : QStringLiteral("No models found");
      auto *empty = pickerLabel(message, 13, theme().textMuted, listHost);
      empty->setAlignment(Qt::AlignCenter);
      empty->setFixedHeight(60);
      listLayout->insertWidget(listLayout->count() - 1, empty);
    }
    listLayout->setEnabled(true);
    listHost->setUpdatesEnabled(true);
  };

  *renderReasoning = [this, effortsHost, effortsLayout,
                      renderReasoningW = std::weak_ptr<std::function<void()>>(renderReasoning)]() mutable {
    auto renderReasoning = renderReasoningW.lock();
    if (!renderReasoning) return;
    const QString &selected = pickerSelected_;
    effortsHost->setUpdatesEnabled(false);
    effortsLayout->setEnabled(false);
    while (QLayoutItem *item = effortsLayout->takeAt(0)) {
      if (QWidget *widget = item->widget()) widget->deleteLater();
      delete item;
    }
    // Levels come from the provider catalog for this model (Auto = the
    // provider default, nothing sent). Models whose provider reports no
    // effort values show Auto only; there is no hard-coded level list.
    QVector<QPair<QString, QString>> levels{{QStringLiteral("auto"), QStringLiteral("Auto")}};
    for (const QString &value : effortsFor(selected)) {
      if (value == QStringLiteral("auto")) continue;
      QString label = value;
      if (!label.isEmpty()) label[0] = label[0].toUpper();
      levels.append({value, label});
    }
    for (const auto &level : levels) {
      auto *pill = new EffortPillButton(level.second, reasoningEffort_ == level.first, effortsHost);
      pill->setObjectName(QStringLiteral("effortPill_") + level.first);
      pill->setProperty("effortLevel", level.first);
      connect(pill, &QAbstractButton::clicked, this, [this, level] {
        close();
        if (onReasoningChanged) onReasoningChanged(level.first);
      });
      pill->show();
      effortsLayout->addWidget(pill);
    }
    effortsLayout->setEnabled(true);
    effortsHost->setUpdatesEnabled(true);
  };

  for (auto it = railButtons.constBegin(); it != railButtons.constEnd(); ++it) {
    const QString id = it.key();
    connect(it.value(), &QAbstractButton::clicked, this, [this, id, railButtons, renderList]() mutable {
      pickerFilter_ = id;
      for (auto other = railButtons.constBegin(); other != railButtons.constEnd(); ++other) {
        other.value()->setChecked(other.key() == id);
      }
      (*renderList)();
    });
  }
  connect(search, &QLineEdit::textChanged, this, [renderList](const QString &) mutable { (*renderList)(); });

  pickerRenderList_ = renderList;
  pickerRenderReasoning_ = renderReasoning;
  (*renderList)();
  (*renderReasoning)();

  if (options_.place) {
    options_.place(card_, anchor_);
  } else {
    QWidget *host = window() ? window() : this;
    const QPoint anchorPos = anchor_->mapTo(host, QPoint(0, 0));
    // Centre on the chip and clamp inside the window so the popover reads as
    // belonging to the control it came from instead of the far edge.
    int x = anchorPos.x() + (anchor_->width() - card->width()) / 2;
    x = qBound(4, x, qMax(4, host->width() - card->width() - 4));
    int y = anchorPos.y() - card->height() - 9;
    if (y < 4) y = anchorPos.y() + anchor_->height() + 9;
    y = qBound(4, y, qMax(4, host->height() - card->height() - 4));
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
  favourites_ = d.favorites;
}

QStringList ModelPicker::effortsFor(const QString &selectedKey) const
{
  const int colon = selectedKey.indexOf(QLatin1Char(':'));
  const QString engine = colon >= 0 ? selectedKey.left(colon) : QStringLiteral("endpoint");
  const QString model = colon >= 0 ? selectedKey.mid(colon + 1) : selectedKey;
  if (engine == QStringLiteral("endpoint") && endpointEfforts_.contains(model)) {
    return endpointEfforts_.value(model);
  }
  // deepseek-v4.1-flash free models are picked by display name but catalogued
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
  // upstream id — the authoritative list for deepseek-v4.1-flash free models when the
  // models.dev catalog has no entry under the display name. Do not leak
  // endpoint-reported efforts into other engines (e.g. opencode CLI).
  if (engine == QStringLiteral("website")) {
    if (endpointEfforts_.contains(lookupModel)) return endpointEfforts_.value(lookupModel);
    if (endpointEfforts_.contains(tail)) return endpointEfforts_.value(tail);
    if (endpointEfforts_.contains(model)) return endpointEfforts_.value(model);
  }
  return {};
}

void ModelPicker::close()
{
  if (!open_) return;
  open_ = false;
  pendingEffortPick_ = false;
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
  if (auto *app = QCoreApplication::instance()) app->removeEventFilter(this);
  if (onClosed) onClosed();
}

bool ModelPicker::eventFilter(QObject *watched, QEvent *event)
{
  if (event->type() == QEvent::KeyPress && watched == pickerSearch_) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (open_ && key->key() == Qt::Key_Escape) {
      close();
      return true;
    }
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
        pendingEffortPick_ = !effortsFor(pickerSelected_).isEmpty();
        if (pickerRenderList_) (*pickerRenderList_)();
        if (pickerRenderReasoning_) (*pickerRenderReasoning_)();
        if (pendingEffortPick_ && card_) {
          const auto buttons = card_->findChildren<QAbstractButton *>();
          for (auto *pill : buttons) {
            if (pill && pill->property("effortLevel").isValid()) {
              pill->setFocus(Qt::OtherFocusReason);
              break;
            }
          }
        }
        return true;
      }
    }
  }
  if (open_) {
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
  const qreal statusH = (statusRow_ && statusRow_->isVisible()) ? statusRow_->height() : 0;
  const qreal rise = layout()->contentsMargins().top();
  const QRectF bounds(0.5, rise + 0.5, width() - 1.0,
                      qMax<qreal>(0, height() - rise - statusH - 1.0));
  const qreal focus = qBound<qreal>(0.0, focusT_, 1.0);
  const bool glass = backdrop::active();
  if (focus > 0.01 && !dragOver_ && !glass) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.alpha(t.violetFocus, 0.14 * focus));
    painter.drawRoundedRect(bounds.adjusted(-2, -2, 2, 2), 18, 18);
  }
  if (dragOver_) {
    painter.setPen(QPen(t.violetFocus, 1.4, Qt::DashLine));
  } else {
    painter.setPen(QPen(mixColor(t.borderTertiary, t.alpha(t.violetFocus, 0.7), focus), 1));
  }
  if (glass) {
    backdrop::paintGlass(this, painter, bounds, 16, backdrop::TintComposer);
    if (dragOver_ || focus > 0.01) {
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(bounds, 16, 16);
    }
  } else if (backdropActive_) {
    // Fallback for a standalone HomeView with a custom background.
    QLinearGradient glass(bounds.topLeft(), bounds.bottomLeft());
    QColor top = t.composerBg;
    QColor bottom = t.composerBg;
    top.setAlpha(t.dark ? 205 : 188);
    bottom.setAlpha(t.dark ? 172 : 158);
    glass.setColorAt(0.0, top);
    glass.setColorAt(1.0, bottom);
    painter.setBrush(glass);
    painter.drawRoundedRect(bounds, 16, 16);
    painter.setPen(QPen(QColor(255, 255, 255, t.dark ? 34 : 70), 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(bounds.adjusted(1, 1, -1, -1), 15, 15);
  } else {
    painter.setBrush(t.composerBg);
    painter.drawRoundedRect(bounds, 16, 16);
  }
  if (dragOver_) {
    painter.save();
    QPainterPath clip;
    clip.addRoundedRect(bounds, 16, 16);
    painter.setClipPath(clip);
    painter.fillRect(bounds, t.alpha(t.violetFocus, 0.10));
    painter.restore();
    const QString hint = QStringLiteral("Drop files to attach");
    const QFont hintFont = uiFont(12, QFont::Medium);
    const QFontMetricsF fm(hintFont);
    const qreal pillW = fm.horizontalAdvance(hint) + 28;
    const QRectF pill(bounds.center().x() - pillW / 2.0, bounds.center().y() - 14, pillW, 28);
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.alpha(t.composerBg, 0.96));
    painter.drawRoundedRect(pill, 14, 14);
    painter.setPen(QPen(t.violetFocus, 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), 13.5, 13.5);
    painter.setFont(hintFont);
    painter.setPen(t.textPrimary);
    painter.drawText(pill, Qt::AlignCenter, hint);
  }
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
      {QStringLiteral("/make-skill"), QStringLiteral("Draft a reusable skill from this chat")},
      {QStringLiteral("/help"), QStringLiteral("List the available commands")},
      {QStringLiteral("/review"), QStringLiteral("Review changes, read-only: /review [uncommitted|staged|branch]")},
      {QStringLiteral("/debug"), QStringLiteral("Debug mode: reproduce, verify with evidence, fix the root cause")},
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

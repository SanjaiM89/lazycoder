// Small themed widgets shared by the whole UI. Everything paints itself from
// the Theme tokens - no stylesheet strings are used.
#pragma once

#include "core/theme.h"

#include <QAbstractButton>
#include <QPixmap>
#include <QVariantAnimation>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QWidget>

#include <functional>

class QFocusEvent;
class QLineEdit;
class QPainter;
class QScreen;

namespace lazycoder {

namespace metrics {
// Metrics of the Electron stylesheet (qoder-rebuild/src/renderer/styles.css):
// --titlebar-h: 40px, --statusbar-h: 24px, a 40px dock with 8px/4px margins
// and a 20px radius, and a plain main area (no card). The sidebar default
// follows the DeepSeek Harness frame: 280px wide, 264px minimum.
constexpr int titlebarHeight = 40;
constexpr int statusbarHeight = 24;
constexpr int sidebarWidth = 280;
constexpr int dockWidth = 40;
constexpr int dockMarginX = 4;
constexpr int dockMarginY = 8;
constexpr int taskHeadHeight = 60; // styles.css .task-head flex-basis

// DeepSeek Harness conversation widths (ui-conversation skeleton): the
// transcript keeps 64% of the conversation area, bounded to 680..880px, and
// the composer card is 32px wider. A dragged width preference overrides the
// adaptive value within the same bounds; 176px stay free for the edge
// handles and gutters around the column.
constexpr int chatContentMin = 680;
constexpr int chatContentMax = 880;
constexpr int chatContentExtra = 32;
constexpr int chatEdgeBudget = 176;
int chatContentWidth(int viewportWidth, int preference = 0);

// Whole-UI zoom for the current screen. Qt already applies the system scale
// factor, so this extra zoom only fits the interface to the logical screen
// size: 100% on small laptops, up to 150% on large desktops. Width or height
// <= 0 means "unknown" and resolves to 100%.
int automaticUiScale(int logicalWidth, int logicalHeight);
int automaticUiScaleForScreen(const QScreen *screen);
} // namespace metrics

const Theme &theme();
void repaintOnThemeChange(QWidget *widget);
QString relativeTime(qint64 epochMs);

// Fades a widget in with an opacity effect, then removes the effect. Used for
// view transitions and the startup splash; a no-op when animations are off.
void fadeIn(QWidget *widget, int durationMs = 240, int delayMs = 0);

enum class Tone { Normal, Muted, Primary, Danger };
enum class ToastKind { Info, Success, Error, Warning };

// Tonal family for IconChip tiles (tool rows, step icons, turn avatar).
enum class ChipTone { Muted, Primary, Success, Warning, Danger, Info };

// Shared rounded search-field styling: an inset glass well with a soft rim
// and an accent focus ring, re-applied on theme changes. Used by the sidebar
// chat/file search, Settings search, Skills, Memory and MCP Discover so every
// search box reads the same instead of a raw native frame.
void applySearchFieldStyle(QLineEdit *field);

void applyHoverWash(QWidget *widget, int radius);

// HIG focus ring: a 2px accent outline drawn inside the control bounds, for
// keyboard focus only. Shared by the custom-painted controls.
void paintHIGFocusRing(QPainter &painter, const QRectF &bounds, qreal radius);

// True when a focus event came from the keyboard (Tab/Backtab/shortcut)
// rather than a mouse click, matching the HIG's focus-ring behaviour.
bool isKeyboardFocusReason(Qt::FocusReason reason);

// Small rounded tile with a centred icon - the modern replacement for the
// bare 16px glyphs that made tool/reasoning rows read as a flat log.
class IconChip : public QWidget {
  Q_OBJECT
public:
  explicit IconChip(const QString &iconName, ChipTone tone = ChipTone::Muted, int size = 24,
                    QWidget *parent = nullptr);
  void setIconName(const QString &name);
  void setTone(ChipTone tone);
  void setChipSize(int pixels);

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  QString icon_;
  ChipTone tone_ = ChipTone::Muted;
  int chipSize_ = 24;
};

class IconButton : public QAbstractButton {
  Q_OBJECT
public:
  explicit IconButton(const QString &iconName, int iconSize = 16, QWidget *parent = nullptr);
  void setIconName(const QString &name);
  // Brand-logo mode: paint this pixmap instead of the monochrome glyph.
  void setCustomPixmap(const QPixmap &pixmap)
  {
    customPixmap_ = pixmap;
    update();
  }
  void setIconSize(int pixels);
  void setTone(Tone tone);
  void setActive(bool active);
  void setRadius(int radius) { radius_ = radius; update(); }
  QSize sizeHint() const override;

protected:
  void paintEvent(QPaintEvent *event) override;
  void enterEvent(QEnterEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void focusInEvent(QFocusEvent *event) override;
  void focusOutEvent(QFocusEvent *event) override;

private:
  QString icon_;
  QPixmap customPixmap_;
  int iconSize_ = 16;
  int radius_ = 7; // .icon-btn radius; dock/nav pass 14 explicitly
  Tone tone_ = Tone::Normal;
  bool active_ = false;
  bool hovered_ = false;
  bool keyboardFocus_ = false; // HIG: show the focus ring for keyboard focus only
};

class PillButton : public QAbstractButton {
  Q_OBJECT
public:
  explicit PillButton(const QString &text, const QString &iconName = QString(), QWidget *parent = nullptr);
  void setText(const QString &text);
  QString text() const { return text_; }
  void setIconName(const QString &name);
  void setCheckedLook(bool checked);
  QSize sizeHint() const override;

protected:
  void paintEvent(QPaintEvent *event) override;
  void enterEvent(QEnterEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void focusInEvent(QFocusEvent *event) override;
  void focusOutEvent(QFocusEvent *event) override;

private:
  QString text_;
  QString icon_;
  bool checkedLook_ = false;
  bool hovered_ = false;
  bool keyboardFocus_ = false;
};

class Avatar : public QWidget {
  Q_OBJECT
public:
  explicit Avatar(const QString &initial, int diameter = 24, QWidget *parent = nullptr);
  void setInitial(const QString &initial);
  void setPixmap(const QPixmap &pixmap);
  void setDiameter(int diameter);

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  QString initial_;
  QPixmap pixmap_;
  int diameter_ = 24;
  // Cache of the last scaled pixmap (paintEvent used to SmoothTransformation-
  // scale the source on every repaint).
  QPixmap scaledCache_;
  QSize scaledTarget_;
  qint64 scaledKey_ = 0;
};

// macOS-style spinning indicator: twelve spokes light in turn, leaving
// a fading trail (user-contributed design). Animates only while visible
// and spinning (start()/stop()); follows the palette text color unless
// setColor() overrides it.
class Spinner : public QWidget {
  Q_OBJECT
public:
  enum class Size { Sm = 16, Md = 20, Lg = 32 };
  Q_ENUM(Size)

  explicit Spinner(Size size = Size::Md, QWidget *parent = nullptr);
  Size spinnerSize() const { return size_; }
  void setSpinnerSize(Size size);
  void setColor(const QColor &color);
  void setThickness(qreal thickness) { thickness_ = thickness; update(); }
  void start();
  void stop();
  bool isSpinning() const { return spinning_; }
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override { return sizeHint(); }

protected:
  void paintEvent(QPaintEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;

private:
  static constexpr int kSpokes = 12;
  static constexpr int kIntervalMs = 83; // 12 steps ≈ 1 revolution/second
  static constexpr qreal kTrailFloor = 0.15;

  Size size_ = Size::Md;
  int step_ = 0;
  QTimer timer_;
  bool spinning_ = false;
  qreal thickness_ = 0; // 0 = auto from size
  QColor color_;
};

// Glisse-style segmented control (iOS 26): glass capsule track, a thumb
// inset 2px that springs between segments, follows drags, and lifts
// (grows + gains shadow) while held. Selected label is medium weight.
class GlassSegmentedControl : public QWidget {
  Q_OBJECT
public:
  explicit GlassSegmentedControl(const QStringList &labels, int heightPx = 28,
                                 QWidget *parent = nullptr);
  void setCurrentIndex(int index, bool animate = true);
  int currentIndex() const { return current_; }
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

signals:
  void currentIndexChanged(int index);

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void focusInEvent(QFocusEvent *event) override;
  void focusOutEvent(QFocusEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  QVector<int> preferredWidths() const;
  QRectF itemRect(int index) const;
  QRectF thumbRect() const;
  int nearestIndex(qreal x) const;
  void selectIndex(int index, bool animate, bool user);
  void animateThumbTo(const QRectF &target);
  void animateLiftTo(qreal target);
  void followPointer(qreal x);

  QStringList labels_;
  int heightPx_ = 28;
  int current_ = 0;
  int preview_ = -1;
  bool pressed_ = false;
  bool hovering_ = false;
  bool keyboardFocus_ = false;
  QRectF thumbFrom_;
  QRectF thumbTo_;
  qreal thumbT_ = 1;
  qreal lift_ = 0;
  QVariantAnimation *thumbAnim_ = nullptr;
  QVariantAnimation *liftAnim_ = nullptr;
};

// Compact 34x20 pill switch (settings-style): violet track when on, animated
// knob, keyboard focus ring. Used by popovers and glass prompts instead of
// the native QCheckBox.
class ToggleSwitch : public QAbstractButton {
  Q_OBJECT
public:
  explicit ToggleSwitch(QWidget *parent = nullptr);
  QSize sizeHint() const override { return QSize(34, 20); }
  QSize minimumSizeHint() const override { return sizeHint(); }
  void setCheckedInstant(bool checked);

protected:
  void paintEvent(QPaintEvent *event) override;
  void focusInEvent(QFocusEvent *event) override;
  void focusOutEvent(QFocusEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  QVariantAnimation *anim_ = nullptr;
  qreal knob_ = 0.0;
  bool keyboardFocus_ = false;
};

class ToastHost : public QWidget {
  Q_OBJECT
signals:
  void toastClicked(const QString &message);
public:
  explicit ToastHost(QWidget *parent = nullptr);
  void showToast(const QString &message, ToastKind kind = ToastKind::Info, int timeoutMs = 3600,
               const QString &title = QString());
  void setAnchorMargin(int margin) { margin_ = margin; }
  void reposition();

private:
  class Toast;
  int margin_ = 16;
  QSet<QString> activeToasts_;
};

// Slim themed scrollbar (8px, rounded handle) used by every scroll area.
class SlimScrollBar : public QScrollBar {
  Q_OBJECT
public:
  explicit SlimScrollBar(Qt::Orientation orientation, QWidget *parent = nullptr);

protected:
  void paintEvent(QPaintEvent *event) override;
};

class ScrollArea : public QScrollArea {
  Q_OBJECT
public:
  explicit ScrollArea(QWidget *parent = nullptr);
  void setBackgroundRole(bool useSubtle);
  void stopSmoothScroll();

protected:
  void wheelEvent(QWheelEvent *event) override;

private:
  void updateBackdrop();
  bool useSubtle_ = true;
  QTimer *smoothTimer_ = nullptr;
  qreal scrollTarget_ = 0.0;
  qreal scrollPos_ = 0.0;
  int lastWrittenValue_ = -1;
  bool smoothActive_ = false;
};

} // namespace lazycoder

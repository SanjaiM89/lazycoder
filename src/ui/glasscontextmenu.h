#pragma once
// Glisse-style ContextMenu for Qt 6 (Widgets), adapted for LazyCode.
// A menu of glass that opens where an area is right-clicked: blurred
// backdrop snapshot, tint + sheen, rim light, springy scale/fade open
// animation growing from the cursor corner, and a sliding hover pill.

#include <QIcon>
#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>
#include <functional>

namespace lazycoder {

// One entry in the menu (same shape as Glisse's MenuItem).
struct GlassMenuItem {
  QString label;
  QIcon icon;    // optional (header: leading avatar/glyph)
  QString shortcut; // optional, right-aligned (e.g. "Ctrl+N")
  std::function<void()> onSelect; // optional
  bool destructive = false;       // red text / red hover pill
  bool disabled = false;
  bool isSeparator = false;
  // Header row (account/project popovers): bold label + optional muted
  // sublabel, not selectable. `icon` is the leading avatar/glyph.
  bool isHeader = false;
  QString sublabel;
  bool chevron = false;                  // trailing submenu chevron
  QIcon trailingIcon;                    // optional header trailing button
  std::function<void()> onTrailingSelect; // header trailing button callback
  // Like onSelect, but receives the item's global row rect (submenus anchor
  // to it). Takes precedence over onSelect when set.
  std::function<void(const QRect &)> onSelectWithRect;

  static GlassMenuItem separator()
  {
    GlassMenuItem item;
    item.isSeparator = true;
    return item;
  }
};

class GlassMenuPopup;

// <ContextMenu items=... aria-label=... disabled=... onOpenChange=...>children</ContextMenu>
class ContextMenu : public QWidget {
  Q_OBJECT
public:
  explicit ContextMenu(QWidget *parent = nullptr);

  // items
  void setItems(const QVector<GlassMenuItem> &items);
  const QVector<GlassMenuItem> &items() const { return items_; }

  // children: what the area holds
  void setContent(QWidget *content);

  // aria-label: names the menu
  void setMenuLabel(const QString &label);

  // disabled: leaves the area with the system / parent's own menu
  void setMenuDisabled(bool disabled) { disabled_ = disabled; }
  bool menuDisabled() const { return disabled_; }

  // Open programmatically at a global position.
  void openAt(const QPoint &globalPos);
  // Open anchored to a widget's top-left. The menu dismisses itself if the
  // anchor (or its window) moves, resizes or hides while it is open, so it can
  // never be left floating away from the control it belongs to.
  void openAt(QWidget *anchor);

signals:
  // onOpenChange: called as the menu opens and closes
  void openChanged(bool open);

protected:
  void contextMenuEvent(QContextMenuEvent *event) override;

private:
  QVector<GlassMenuItem> items_;
  QString label_;
  bool disabled_ = false;
  QPointer<GlassMenuPopup> popup_;
};

// Opens a glass menu at a global position without blocking; the menu and its
// popup clean themselves up when dismissed.
void showGlassMenu(QWidget *owner, const QVector<GlassMenuItem> &items,
                   const QPoint &globalPos, const QString &label = QString());

} // namespace lazycoder

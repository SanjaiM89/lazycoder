#include "ui/projectswitcher.h"
#include "ui/glass_surfaces.h"

#include "core/theme.h"
#include "ui/glassbutton.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include "ui/glasscontextmenu.h"

#include <QDesktopServices>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QUrl>
#include <QVBoxLayout>

namespace lazycoder {

namespace {

// Two-line workspace row: folder glyph, title, muted path and the trailing
// check that marks the current workspace (DSH workspace picker rows).
class WorkspaceItemDelegate : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
  {
    return QSize(0, 50);
  }

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override
  {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const QRectF row = QRectF(option.rect).adjusted(4, 1, -4, -1);
    const bool selected = option.state & QStyle::State_Selected;
    const bool hover = option.state & QStyle::State_MouseOver;
    if (selected || hover) {
      if (!backdrop::surface(const_cast<QWidget *>(option.widget), *painter, row, 8,
                             backdrop::Level::Control)) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(selected ? t.bgActive : t.bgHover);
        painter->drawRoundedRect(row, 8, 8);
      } else if (selected) {
        const QColor ac = backdrop::accent();
        painter->setPen(QPen(QColor(ac.red(), ac.green(), ac.blue(), 120), 1));
        painter->setBrush(QColor(ac.red(), ac.green(), ac.blue(), 40));
        painter->drawRoundedRect(row.adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
      }
    }
    const QString title = index.data(Qt::DisplayRole).toString();
    const QString path = index.data(Qt::UserRole + 1).toString();
    paintIcon(*painter, QStringLiteral("folder"),
              QRectF(row.left() + 10, row.center().y() - 8, 16, 16),
              selected ? t.primary : t.textTertiary);
    const QRectF textRect(row.left() + 34, row.top() + 4, row.width() - 62, 20);
    painter->setFont(uiFont(12, QFont::Medium));
    painter->setPen(selected ? t.textPrimary : t.textSecondary);
    painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                      QFontMetrics(painter->font()).elidedText(title, Qt::ElideRight,
                                                              int(textRect.width())));
    const QRectF pathRect(row.left() + 34, row.top() + 24, row.width() - 50, 15);
    painter->setFont(uiFont(10));
    painter->setPen(t.textMuted);
    painter->drawText(pathRect, Qt::AlignVCenter | Qt::AlignLeft,
                      QFontMetrics(painter->font()).elidedText(path, Qt::ElideMiddle,
                                                              int(pathRect.width())));
    if (selected) {
      paintIcon(*painter, QStringLiteral("check"),
                QRectF(row.right() - 22, row.center().y() - 6, 12, 12), t.primary);
    }
    painter->restore();
  }
};

} // namespace

ProjectSwitcher::ProjectSwitcher(const QStringList &projects, const QString &current,
                                 QWidget *parent)
    : QDialog(parent, Qt::Popup)
{
  setFixedSize(420, 500);
  setAttribute(Qt::WA_Hover);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setAutoFillBackground(false);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(14, 12, 14, 12);
  layout->setSpacing(8);

  auto *title = new QLabel(QStringLiteral("Workspaces"), this);
  title->setFont(uiFont(13, QFont::DemiBold));
  layout->addWidget(title);
  auto *subtitle = new QLabel(
      QStringLiteral("Switch the project the agent works in, or add another folder."), this);
  subtitle->setFont(uiFont(10));
  subtitle->setWordWrap(true);
  {
    QPalette palette = subtitle->palette();
    palette.setColor(QPalette::WindowText, theme().textTertiary);
    subtitle->setPalette(palette);
  }
  layout->addWidget(subtitle);

  search_ = new QLineEdit(this);
  search_->setPlaceholderText(QStringLiteral("Search workspaces…"));
  search_->setAccessibleName(QStringLiteral("Search workspaces"));
  search_->setClearButtonEnabled(true);
  search_->setFont(uiFont(12));
  search_->addAction(QIcon(iconPixmap(QStringLiteral("search"), 12, theme().textMuted,
                                     devicePixelRatioF())),
                     QLineEdit::LeadingPosition);
  applySearchFieldStyle(search_);
  search_->installEventFilter(this);
  layout->addWidget(search_);

  list_ = new QListWidget(this);
  list_->setFrameShape(QFrame::NoFrame);
  list_->setFont(uiFont(12));
  list_->setMouseTracking(true);
  list_->setItemDelegate(new WorkspaceItemDelegate(list_));
  list_->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  list_->setContextMenuPolicy(Qt::CustomContextMenu);
  QPalette listPalette = list_->palette();
  listPalette.setColor(QPalette::Base, Qt::transparent);
  listPalette.setColor(QPalette::Highlight, Qt::transparent);
  listPalette.setColor(QPalette::HighlightedText, theme().textPrimary);
  list_->setPalette(listPalette);
  for (const QString &path : projects) {
    auto *item = new QListWidgetItem(QFileInfo(path).fileName(), list_);
    item->setData(Qt::UserRole, path);
    item->setData(Qt::UserRole + 1, path);
    item->setToolTip(path);
    if (path == current) list_->setCurrentItem(item);
  }
  layout->addWidget(list_, 1);

  noResults_ = new QLabel(QStringLiteral("No matching workspaces"), this);
  noResults_->setAlignment(Qt::AlignCenter);
  noResults_->setFont(uiFont(11));
  {
    QPalette palette = noResults_->palette();
    palette.setColor(QPalette::WindowText, theme().textMuted);
    noResults_->setPalette(palette);
  }
  noResults_->hide();
  layout->addWidget(noResults_);

  auto *footer = new QHBoxLayout;
  footer->setSpacing(8);
  auto *add = new GlassButton(QStringLiteral("Add workspace…"), this);
  add->setObjectName(QStringLiteral("addWorkspace"));
  add->setPrimary(true);
  connect(add, &QAbstractButton::clicked, this, [this] {
    addRequested_ = true;
    accept();
  });
  footer->addWidget(add);
  footer->addStretch(1);
  auto *cancel = new GlassButton(QStringLiteral("Cancel"), this);
  cancel->setObjectName(QStringLiteral("cancelWorkspace"));
  connect(cancel, &QAbstractButton::clicked, this, &QDialog::reject);
  footer->addWidget(cancel);
  layout->addLayout(footer);

  connect(search_, &QLineEdit::textChanged, this, [this](const QString &text) { filter(text); });
  connect(search_, &QLineEdit::returnPressed, this, [this] {
    if (list_->currentItem() && !list_->currentItem()->isHidden()) accept();
  });
  connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem *) { accept(); });
  connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem *) { accept(); });
  connect(list_, &QListWidget::customContextMenuRequested, this, [this](const QPoint &position) {
    QListWidgetItem *item = list_->itemAt(position);
    if (!item) return;
    const QString path = item->data(Qt::UserRole).toString();
    QVector<GlassMenuItem> items;
    GlassMenuItem openItem;
    openItem.label = QStringLiteral("Open workspace");
    openItem.onSelect = [this] { accept(); };
    GlassMenuItem revealItem;
    revealItem.label = QStringLiteral("Reveal in file manager");
    revealItem.onSelect = [path] { QDesktopServices::openUrl(QUrl::fromLocalFile(path)); };
    GlassMenuItem removeItem;
    removeItem.label = QStringLiteral("Remove from workspaces");
    removeItem.destructive = true;
    removeItem.onSelect = [this, path] {
      removed_ << path;
      for (int i = 0; i < list_->count(); ++i) {
        if (list_->item(i)->data(Qt::UserRole).toString() == path) {
          delete list_->takeItem(i);
          break;
        }
      }
      filter(search_->text());
    };
    items << openItem << revealItem << GlassMenuItem::separator() << removeItem;
    showGlassMenu(this, items, list_->viewport()->mapToGlobal(position),
                  QStringLiteral("Workspace actions"));
  });
  search_->setFocus();
}

QString ProjectSwitcher::chosen() const
{
  return list_->currentItem() ? list_->currentItem()->data(Qt::UserRole).toString()
                              : QString();
}

bool ProjectSwitcher::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == search_ && event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) {
      const int step = key->key() == Qt::Key_Down ? 1 : -1;
      const int count = list_->count();
      int row = list_->currentRow();
      for (int i = 0; i < count; ++i) {
        row += step;
        if (row < 0 || row >= count) break;
        if (!list_->item(row)->isHidden()) {
          list_->setCurrentRow(row);
          list_->scrollToItem(list_->item(row));
          break;
        }
      }
      return true;
    }
  }
  return QDialog::eventFilter(watched, event);
}

void ProjectSwitcher::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  if (backdrop::surface(this, painter, bounds, 10, backdrop::Level::Popup)) return;
  painter.setPen(QPen(theme().border, 1));
  painter.setBrush(theme().bgElevated);
  painter.drawRoundedRect(bounds, 10, 10);
}

void ProjectSwitcher::filter(const QString &text)
{
  const QString needle = text.trimmed().toLower();
  int visible = 0;
  QListWidgetItem *firstVisible = nullptr;
  for (int row = 0; row < list_->count(); ++row) {
    QListWidgetItem *item = list_->item(row);
    const QString path = item->data(Qt::UserRole).toString();
    const bool match = needle.isEmpty() || item->text().toLower().contains(needle)
        || path.toLower().contains(needle);
    item->setHidden(!match);
    if (match) {
      ++visible;
      if (!firstVisible) firstVisible = item;
    }
  }
  // Keep a visible selection so Enter and the checked row agree with the
  // filtered list.
  if ((!list_->currentItem() || list_->currentItem()->isHidden()) && firstVisible) {
    list_->setCurrentItem(firstVisible);
  }
  noResults_->setVisible(visible == 0);
}

} // namespace lazycoder

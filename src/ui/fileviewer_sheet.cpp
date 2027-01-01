#include "ui/fileviewerparts.h"

#include "ui/filepreview.h"
#include "ui/widgets.h"

#include <QAbstractTableModel>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <climits>
#include <functional>
#include <QRegularExpression>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <cmath>

namespace lazycoder {

namespace {

qint64 sheetKey(int row, int col)
{
  return (qint64(row) << 20) | qint64(col);
}

class SheetModel : public QAbstractTableModel {
public:
  explicit SheetModel(QSharedPointer<SheetData> sheet, QObject *parent = nullptr)
      : QAbstractTableModel(parent), sheet_(std::move(sheet))
  {
  }

  int rowCount(const QModelIndex &parent = QModelIndex()) const override
  {
    return parent.isValid() ? 0 : sheet_->rowCount;
  }
  int columnCount(const QModelIndex &parent = QModelIndex()) const override
  {
    return parent.isValid() ? 0 : sheet_->colCount;
  }

  QVariant data(const QModelIndex &index, int role) const override
  {
    if (!index.isValid()) return {};
    const qint64 key = sheetKey(index.row(), index.column());
    const CellStyle *style = styleAt(index.row(), index.column());
    switch (role) {
    case Qt::DisplayRole: {
      const auto it = sheet_->displays.constFind(key);
      if (it != sheet_->displays.constEnd()) return it.value();
      return sheet_->values.value(key);
    }
    case Qt::EditRole:
    case Qt::UserRole:
      return sheet_->values.value(key);
    case Qt::UserRole + 1:
      return sheet_->formulas.value(key);
    case Qt::ToolTipRole: {
      const QString formula = sheet_->formulas.value(key);
      if (!formula.isEmpty()) return QStringLiteral("=") + formula;
      return sheet_->displays.value(key);
    }
    case Qt::ForegroundRole:
      if (style && style->hasColor) return QBrush(style->color);
      break;
    case Qt::BackgroundRole:
      if (style && style->hasFill) return QBrush(style->fill);
      break;
    case Qt::FontRole: {
      if (style && (style->bold || style->italic)) {
        QFont f = uiFont(11);
        f.setBold(style->bold);
        f.setItalic(style->italic);
        return f;
      }
      break;
    }
    case Qt::TextAlignmentRole:
      if (style && !style->align.isEmpty()) {
        if (style->align == QStringLiteral("center")) return int(Qt::AlignCenter);
        if (style->align == QStringLiteral("right")) return int(Qt::AlignRight | Qt::AlignVCenter);
        if (style->align == QStringLiteral("left")) return int(Qt::AlignLeft | Qt::AlignVCenter);
      }
      break;
    default:
      break;
    }
    return {};
  }

  QVariant headerData(int section, Qt::Orientation orientation, int role) const override
  {
    if (role != Qt::DisplayRole) return {};
    if (orientation == Qt::Horizontal) return excelColumnName(section);
    return section + 1;
  }

  const SheetData &sheet() const { return *sheet_; }
  QSharedPointer<SheetData> sharedSheet() const { return sheet_; }

  bool isNumericRow(const QModelIndex &index) const
  {
    const QString raw = sheet_->values.value(sheetKey(index.row(), index.column()));
    bool ok = false;
    raw.toDouble(&ok);
    return ok;
  }

private:
  const CellStyle *styleAt(int row, int col) const
  {
    const auto it = sheet_->cellStyles.constFind(sheetKey(row, col));
    if (it == sheet_->cellStyles.constEnd()) return nullptr;
    const int idx = it.value();
    if (idx < 0 || idx >= sheet_->styles.size()) return nullptr;
    return &sheet_->styles.at(idx);
  }

  QSharedPointer<SheetData> sheet_;
};

class SheetProxy : public QSortFilterProxyModel {
public:
  explicit SheetProxy(QObject *parent = nullptr) : QSortFilterProxyModel(parent)
  {
    setFilterCaseSensitivity(Qt::CaseInsensitive);
    setFilterKeyColumn(-1);
    setDynamicSortFilter(false);
  }

  void setNeedle(const QString &text)
  {
    needle_ = text.trimmed();
    invalidateFilter();
  }
  bool hasNeedle() const { return !needle_.isEmpty(); }

protected:
  bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override
  {
    if (needle_.isEmpty()) return true;
    auto *model = static_cast<SheetModel *>(sourceModel());
    const SheetData &sheet = model->sheet();
    // Search formatted display text and raw value for the row.
    for (int col = 0; col < sheet.colCount; ++col) {
      const qint64 key = sheetKey(sourceRow, col);
      const QString display = sheet.displays.value(key);
      if (display.contains(needle_, Qt::CaseInsensitive)) return true;
      const QString raw = sheet.values.value(key);
      if (raw != display && raw.contains(needle_, Qt::CaseInsensitive)) return true;
    }
    return false;
  }

  bool lessThan(const QModelIndex &left, const QModelIndex &right) const override
  {
    auto *model = static_cast<SheetModel *>(sourceModel());
    const SheetData &sheet = model->sheet();
    const QString a = sheet.values.value(sheetKey(left.row(), left.column()));
    const QString b = sheet.values.value(sheetKey(right.row(), right.column()));
    if (a.isEmpty() && b.isEmpty()) return false;
    if (a.isEmpty()) return false; // empty sorts last
    if (b.isEmpty()) return true;
    bool okA = false, okB = false;
    const double na = a.toDouble(&okA);
    const double nb = b.toDouble(&okB);
    if (okA && okB) return na < nb;
    return QString::localeAwareCompare(a, b) < 0;
  }

private:
  QString needle_;
};

bool parseRange(const QString &ref, int *r1, int *c1, int *r2, int *c2)
{
  static const QRegularExpression re(QStringLiteral("^([A-Za-z]+)([0-9]+)(?::([A-Za-z]+)([0-9]+))?$"));
  const auto m = re.match(ref);
  if (!m.hasMatch()) return false;
  auto colOf = [](QString letters) {
    int c = 0;
    for (const QChar ch : letters.toUpper())
      c = c * 26 + (ch.unicode() - QLatin1Char('A').unicode() + 1);
    return c - 1;
  };
  *r1 = m.captured(2).toInt() - 1;
  *c1 = colOf(m.captured(1));
  if (m.captured(3).isEmpty()) {
    *r2 = *r1;
    *c2 = *c1;
  } else {
    *r2 = m.captured(4).toInt() - 1;
    *c2 = colOf(m.captured(3));
  }
  return *r1 >= 0 && *c1 >= 0 && *r2 >= *r1 && *c2 >= *c1;
}

QString selectionTsv(const QModelIndexList &selection, const QAbstractItemModel *model)
{
  if (selection.isEmpty()) return {};
  int minRow = INT_MAX, maxRow = -1, minCol = INT_MAX, maxCol = -1;
  for (const QModelIndex &index : selection) {
    minRow = qMin(minRow, index.row());
    maxRow = qMax(maxRow, index.row());
    minCol = qMin(minCol, index.column());
    maxCol = qMax(maxCol, index.column());
  }
  QStringList lines;
  for (int r = minRow; r <= maxRow; ++r) {
    QStringList cells;
    for (int c = minCol; c <= maxCol; ++c) {
      QModelIndex idx = model->index(r, c);
      cells.append(model->data(idx, Qt::DisplayRole).toString());
    }
    lines.append(cells.join(QLatin1Char('\t')));
  }
  return lines.join(QLatin1Char('\n'));
}

class SheetTable : public QTableView {
public:
  explicit SheetTable(QWidget *parent = nullptr) : QTableView(parent) {}

  std::function<void()> copyHandler;

protected:
  void keyPressEvent(QKeyEvent *event) override
  {
    if (event->matches(QKeySequence::Copy)) {
      if (copyHandler) copyHandler();
      return;
    }
    QTableView::keyPressEvent(event);
  }
};

class SheetPage : public QWidget {
public:
  SheetPage(QSharedPointer<SheetData> data, QLineEdit *formulaBar, QWidget *parent = nullptr)
      : QWidget(parent), sheet(data)
  {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    model = new SheetModel(sheet, this);
    proxy = new SheetProxy(this);
    proxy->setSourceModel(model);
    table = new SheetTable(this);
    table->setObjectName(QStringLiteral("sheetTable"));
    table->setModel(proxy);
    table->setAlternatingRowColors(true);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table->setSelectionBehavior(QAbstractItemView::SelectItems);
    table->horizontalHeader()->setDefaultSectionSize(96);
    table->horizontalHeader()->setMinimumSectionSize(24);
    table->verticalHeader()->setDefaultSectionSize(22);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->setWordWrap(false);
    applyWidths();
    applyMerges();
    layout->addWidget(table, 1);

    QObject::connect(table->selectionModel(), &QItemSelectionModel::currentChanged, this,
                     [this, formulaBar](const QModelIndex &current) {
                       if (!formulaBar) return;
                       if (!current.isValid()) {
                         formulaBar->clear();
                         return;
                       }
                       const QModelIndex src = proxy->mapToSource(current);
                       const QString formula =
                           sheet->formulas.value(sheetKey(src.row(), src.column()));
                       if (!formula.isEmpty())
                         formulaBar->setText(QStringLiteral("=") + formula);
                       else
                         formulaBar->setText(sheet->values.value(sheetKey(src.row(), src.column())));
                     });
    table->copyHandler = [this] {
      const QString text = selectionTsv(table->selectionModel()->selectedIndexes(), proxy);
      if (!text.isEmpty()) QApplication::clipboard()->setText(text);
    };
  }

  void applyWidths()
  {
    for (int c = 0; c < sheet->colCount; ++c) {
      const int w = sheet->colWidths.value(c, 0);
      table->setColumnWidth(c, w > 0 ? qBound(24, w, 800) : 96);
    }
  }

  void applyMerges()
  {
    if (proxy->hasNeedle() || sorted_)
      return;
    for (const QString &range : sheet->merges) {
      int r1, c1, r2, c2;
      if (parseRange(range, &r1, &c1, &r2, &c2))
        table->setSpan(r1, c1, r2 - r1 + 1, c2 - c1 + 1);
    }
  }

  void setFilter(const QString &text)
  {
    const bool hadNeedle = proxy->hasNeedle();
    proxy->setNeedle(text);
    if (proxy->hasNeedle()) {
      table->clearSpans();
    } else if (hadNeedle && !sorted_) {
      applyMerges();
    }
  }

  void setSort(int column, Qt::SortOrder order)
  {
    sorted_ = column >= 0;
    if (column < 0) {
      proxy->sort(-1);
      table->clearSpans();
      applyMerges();
    } else {
      table->clearSpans();
      proxy->sort(column, order);
    }
  }

  bool findNext(const QString &needle, int fromRow, int fromCol, QModelIndex *found)
  {
    if (needle.isEmpty()) return false;
    const int rows = proxy->rowCount();
    const int cols = proxy->columnCount();
    if (rows == 0 || cols == 0) return false;
    int start = fromRow * cols + fromCol + 1;
    const int total = rows * cols;
    for (int step = 0; step < total; ++step) {
      const int idx = (start + step) % total;
      const QModelIndex mi = proxy->index(idx / cols, idx % cols);
      if (proxy->data(mi, Qt::DisplayRole).toString().contains(needle, Qt::CaseInsensitive)) {
        *found = mi;
        return true;
      }
    }
    return false;
  }

  QSharedPointer<SheetData> sheet;
  SheetModel *model = nullptr;
  SheetProxy *proxy = nullptr;
  SheetTable *table = nullptr;
  bool sorted_ = false;
};

} // namespace

QWidget *makeSpreadsheetViewer(const SpreadsheetData &data, QWidget *parent)
{
  auto *root = new QWidget(parent);
  root->setObjectName(QStringLiteral("spreadsheetViewer"));
  auto *layout = new QVBoxLayout(root);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  auto *bar = new QWidget(root);
  auto *barLayout = new QHBoxLayout(bar);
  barLayout->setContentsMargins(8, 6, 8, 6);
  barLayout->setSpacing(6);
  auto *fxLabel = new QLabel(QStringLiteral("fx"), bar);
  fxLabel->setFont(uiFont(10, QFont::DemiBold));
  auto *formulaBar = new QLineEdit(bar);
  formulaBar->setObjectName(QStringLiteral("sheetFormulaBar"));
  formulaBar->setReadOnly(true);
  formulaBar->setFont(codeFont(10));
  formulaBar->setPlaceholderText(QStringLiteral("Select a cell to see its value or formula"));
  barLayout->addWidget(fxLabel);
  barLayout->addWidget(formulaBar, 1);
  layout->addWidget(bar);

  auto *tools = new QWidget(root);
  auto *toolsLayout = new QHBoxLayout(tools);
  toolsLayout->setContentsMargins(8, 4, 8, 6);
  toolsLayout->setSpacing(6);
  auto *search = new QLineEdit(tools);
  search->setObjectName(QStringLiteral("sheetSearch"));
  search->setPlaceholderText(QStringLiteral("Find in sheet\u2026"));
  search->setClearButtonEnabled(true);
  search->setMaximumWidth(190);
  auto *filter = new QLineEdit(tools);
  filter->setObjectName(QStringLiteral("sheetFilter"));
  filter->setPlaceholderText(QStringLiteral("Filter rows\u2026"));
  filter->setClearButtonEnabled(true);
  filter->setMaximumWidth(190);
  auto *sortColumn = new QComboBox(tools);
  sortColumn->setObjectName(QStringLiteral("sheetSortColumn"));
  sortColumn->addItem(QStringLiteral("Sort: off"), -1);
  auto *sortOrder = new QToolButton(tools);
  sortOrder->setText(QStringLiteral("Asc"));
  sortOrder->setCheckable(true);
  sortOrder->setObjectName(QStringLiteral("sheetSortOrder"));
  auto *copy = new QToolButton(tools);
  copy->setText(QStringLiteral("Copy"));
  copy->setToolTip(QStringLiteral("Copy selected cells (Ctrl+C)"));
  toolsLayout->addWidget(search);
  toolsLayout->addWidget(filter);
  toolsLayout->addWidget(sortColumn);
  toolsLayout->addWidget(sortOrder);
  toolsLayout->addWidget(copy);
  toolsLayout->addStretch(1);
  layout->addWidget(tools);

  auto *tabs = new QTabWidget(root);
  tabs->setObjectName(QStringLiteral("sheetTabs"));
  tabs->setDocumentMode(true);
  layout->addWidget(tabs, 1);

  QVector<SheetPage *> pages;
  int maxCols = 0;
  for (int i = 0; i < data.sheets.size(); ++i) {
    auto sheet = QSharedPointer<SheetData>::create(data.sheets.at(i));
    auto *page = new SheetPage(sheet, formulaBar, tabs);
    pages.append(page);
    QString title = sheet->name;
    if (sheet->truncated) title += QStringLiteral(" (truncated)");
    tabs->addTab(page, title);
    maxCols = qMax(maxCols, qMin(sheet->colCount, 200));
  }
  for (int c = 0; c < maxCols; ++c)
    sortColumn->addItem(excelColumnName(c), c);

  auto currentPage = [tabs, pages]() -> SheetPage * {
    const int idx = tabs->currentIndex();
    return idx >= 0 && idx < pages.size() ? pages.at(idx) : nullptr;
  };

  QObject::connect(search, &QLineEdit::returnPressed, root, [search, currentPage] {
    SheetPage *page = currentPage();
    if (!page) return;
    QModelIndex found;
    QModelIndex current = page->table->currentIndex();
    const int fromRow = current.isValid() ? current.row() : -1;
    const int fromCol = current.isValid() ? current.column() : -1;
    if (page->findNext(search->text(), fromRow, fromCol, &found)
        || page->findNext(search->text(), -1, -1, &found)) {
      page->table->setCurrentIndex(found);
      page->table->scrollTo(found, QAbstractItemView::PositionAtCenter);
    }
  });
  QObject::connect(filter, &QLineEdit::textChanged, root, [currentPage](const QString &text) {
    if (SheetPage *page = currentPage()) page->setFilter(text);
  });
  auto applySort = [sortColumn, sortOrder, pages] {
    const int col = sortColumn->currentData().toInt();
    const Qt::SortOrder order =
        sortOrder->isChecked() ? Qt::DescendingOrder : Qt::AscendingOrder;
    // Apply the same sort to every sheet so switching tabs keeps it.
    for (SheetPage *page : pages) page->setSort(col, order);
  };
  QObject::connect(sortColumn, &QComboBox::currentIndexChanged, root, [applySort](int) { applySort(); });
  QObject::connect(sortOrder, &QToolButton::toggled, root, [applySort, sortOrder](bool on) {
    sortOrder->setText(on ? QStringLiteral("Desc") : QStringLiteral("Asc"));
    applySort();
  });
  QObject::connect(tabs, &QTabWidget::currentChanged, root, [tabs, pages, filter, currentPage, sortColumn, sortOrder](int) {
    if (SheetPage *page = currentPage()) {
      page->setFilter(filter->text());
      const int col = sortColumn->currentData().toInt();
      if (col >= 0)
        page->setSort(col, sortOrder->isChecked() ? Qt::DescendingOrder : Qt::AscendingOrder);
    }
    Q_UNUSED(tabs);
  });
  QObject::connect(copy, &QToolButton::clicked, root, [currentPage] {
    SheetPage *page = currentPage();
    if (page && page->table->copyHandler) page->table->copyHandler();
  });
  return root;
}

} // namespace lazycoder

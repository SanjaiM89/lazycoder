#include "ide/ui/CommandPalette.h"

#include "core/theme.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QDirIterator>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <algorithm>

namespace {

// Reuses the agent panel's floating palette visual language (ProjectSwitcher):
// translucent rounded surface, leading search field, slim scrollbar, icon +
// title + muted subtitle rows with subtle hover/selection fills.
class PaletteItemDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override
    {
        const QString sub = index.data(Qt::UserRole + 1).toString();
        return QSize(0, sub.isEmpty() ? 38 : 46);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        const lazycoder::Theme &t = lazycoder::theme();
        const QRectF row = QRectF(option.rect).adjusted(4, 1, -4, -1);
        const bool selected = option.state & QStyle::State_Selected;
        const bool hover = option.state & QStyle::State_MouseOver;
        if (selected || hover) {
            if (!lazycoder::backdrop::surface(const_cast<QWidget *>(option.widget), *painter, row, 8,
                                              lazycoder::backdrop::Level::Control)) {
                painter->setPen(Qt::NoPen);
                painter->setBrush(selected ? t.bgActive : t.bgHover);
                painter->drawRoundedRect(row, 8, 8);
            } else if (selected) {
                const QColor ac = lazycoder::backdrop::accent();
                painter->setPen(QPen(QColor(ac.red(), ac.green(), ac.blue(), 120), 1));
                painter->setBrush(QColor(ac.red(), ac.green(), ac.blue(), 40));
                painter->drawRoundedRect(row.adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
            }
        }
        const QString title = index.data(Qt::DisplayRole).toString();
        const QString sub = index.data(Qt::UserRole + 1).toString();
        const QString iconName = index.data(Qt::UserRole + 2).toString();
        lazycoder::paintIcon(*painter, iconName.isEmpty() ? QStringLiteral("command") : iconName,
                             QRectF(row.left() + 10, row.center().y() - 7, 14, 14),
                             selected ? t.primary : t.textTertiary);

        const int textLeft = int(row.left()) + 32;
        const int textW = qMax(20, int(row.width()) - 46);
        if (sub.isEmpty()) {
            painter->setFont(lazycoder::uiFont(12, selected ? QFont::DemiBold : QFont::Medium));
            painter->setPen(selected ? t.textPrimary : t.textSecondary);
            painter->drawText(QRectF(textLeft, row.top(), textW, row.height()),
                              Qt::AlignVCenter | Qt::AlignLeft,
                              QFontMetrics(painter->font()).elidedText(title, Qt::ElideRight, textW));
        } else {
            painter->setFont(lazycoder::uiFont(12, QFont::Medium));
            painter->setPen(selected ? t.textPrimary : t.textSecondary);
            painter->drawText(QRectF(textLeft, row.top() + 4, textW, 20),
                              Qt::AlignVCenter | Qt::AlignLeft,
                              QFontMetrics(painter->font()).elidedText(title, Qt::ElideRight, textW));
            painter->setFont(lazycoder::uiFont(10));
            painter->setPen(t.textMuted);
            painter->drawText(QRectF(textLeft, row.top() + 23, textW, 16),
                              Qt::AlignVCenter | Qt::AlignLeft,
                              QFontMetrics(painter->font()).elidedText(sub, Qt::ElideMiddle, textW));
        }
        if (selected) {
            lazycoder::paintIcon(*painter, QStringLiteral("chevron-right"),
                                 QRectF(row.right() - 20, row.center().y() - 6, 12, 12), t.primary);
        }
        painter->restore();
    }
};

} // namespace

CommandPalette::CommandPalette(QWidget *parent)
    : QDialog(parent, Qt::Popup | Qt::FramelessWindowHint)
{
    setWindowTitle(QStringLiteral("Quick Open"));
    resize(600, 440);
    setObjectName(QStringLiteral("commandPalette"));
    setAttribute(Qt::WA_Hover);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAutoFillBackground(false);

    auto *l = new QVBoxLayout(this);
    l->setContentsMargins(14, 12, 14, 12);
    l->setSpacing(8);

    m_input = new QLineEdit(this);
    m_input->setObjectName(QStringLiteral("commandPaletteInput"));
    m_input->setPlaceholderText(QStringLiteral("Type a command (>), filename, or symbol (@)…"));
    m_input->setClearButtonEnabled(true);
    m_input->setFont(lazycoder::uiFont(12));
    m_input->addAction(QIcon(lazycoder::iconPixmap(QStringLiteral("search"), 12,
                                                   lazycoder::theme().textMuted,
                                                   devicePixelRatioF())),
                       QLineEdit::LeadingPosition);
    lazycoder::applySearchFieldStyle(m_input);
    m_input->installEventFilter(this);
    l->addWidget(m_input);

    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("commandPaletteList"));
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setMouseTracking(true);
    m_list->setCursor(Qt::PointingHandCursor);
    m_list->viewport()->setCursor(Qt::PointingHandCursor);
    m_list->setItemDelegate(new PaletteItemDelegate(m_list));
    m_list->setVerticalScrollBar(new lazycoder::SlimScrollBar(Qt::Vertical));
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    QPalette listPalette = m_list->palette();
    listPalette.setColor(QPalette::Base, Qt::transparent);
    listPalette.setColor(QPalette::Highlight, Qt::transparent);
    listPalette.setColor(QPalette::HighlightedText, lazycoder::theme().textPrimary);
    m_list->setPalette(listPalette);
    l->addWidget(m_list, 1);

    auto *esc = new QShortcut(QKeySequence(Qt::Key_Escape), this, nullptr, nullptr,
                              Qt::WidgetWithChildrenShortcut);
    connect(esc, &QShortcut::activated, this, &CommandPalette::reject);

    connect(m_input, &QLineEdit::textChanged, this, &CommandPalette::refresh);
    connect(m_input, &QLineEdit::returnPressed, this, [this] {
        if (m_list->currentItem())
            emit m_list->itemActivated(m_list->currentItem());
        else if (m_list->count() > 0)
            emit m_list->itemActivated(m_list->item(0));
    });
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) {
        if (it) emit m_list->itemActivated(it);
    });
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem *it) {
        if (!it) return;
        const QString data = it->data(Qt::UserRole).toString();
        if (m_mode == Mode::Files) {
            accept();
            emit openFilePicked(data);
            return;
        }
        if (m_mode == Mode::Symbols) {
            accept();
            emit symbolPicked(data);
            return;
        }
        for (const auto &c : m_all) {
            if (c.id == data && c.run) {
                accept();
                c.run();
                return;
            }
        }
    });
}

void CommandPalette::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    if (lazycoder::backdrop::surface(this, painter, bounds, 10, lazycoder::backdrop::Level::Popup))
        return;
    painter.setPen(QPen(lazycoder::theme().border, 1));
    painter.setBrush(lazycoder::theme().bgElevated);
    painter.drawRoundedRect(bounds, 10, 10);
}

bool CommandPalette::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) {
            const int step = key->key() == Qt::Key_Down ? 1 : -1;
            const int count = m_list->count();
            if (count > 0) {
                int row = m_list->currentRow();
                if (row < 0) row = (step > 0 ? 0 : count - 1);
                else row = qBound(0, row + step, count - 1);
                m_list->setCurrentRow(row);
                m_list->scrollToItem(m_list->item(row));
            }
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void CommandPalette::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Escape) {
        reject();
        return;
    }
    if (e->key() == Qt::Key_Down) {
        m_list->setCurrentRow(qMin(m_list->count() - 1, m_list->currentRow() + 1));
        return;
    }
    if (e->key() == Qt::Key_Up) {
        m_list->setCurrentRow(qMax(0, m_list->currentRow() - 1));
        return;
    }
    QDialog::keyPressEvent(e);
}

void CommandPalette::positionPalette()
{
    if (parentWidget()) {
        const QRect pr = parentWidget()->rect();
        const QPoint origin = parentWidget()->mapToGlobal(QPoint(0, 0));
        const int w = qMin(620, pr.width() - 40);
        const int h = qMin(440, pr.height() - 80);
        const int x = origin.x() + (pr.width() - w) / 2;
        const int y = origin.y() + qMax(42, pr.height() / 10);
        setGeometry(x, y, w, h);
    }
}

int CommandPalette::fuzzy(const QString &needle, const QString &hay)
{
    if (needle.isEmpty()) return 0;
    int score = 0, hi = 0;
    const QString n = needle.toLower(), h = hay.toLower();
    for (const QChar c : n) {
        const int at = h.indexOf(c, hi);
        if (at < 0) return -1;
        score += (at == hi) ? 2 : 1;
        hi = at + 1;
    }
    if (h.startsWith(n)) score += 5;
    return score;
}

void CommandPalette::setCommands(const QList<PaletteCommand> &cmds)
{
    m_all = cmds;
    if (m_mode == Mode::Commands) refresh(m_input ? m_input->text() : QString());
}

void CommandPalette::showForCommands()
{
    m_mode = Mode::Commands;
    m_input->setPlaceholderText(QStringLiteral("Type a command…"));
    m_input->clear();
    refresh({});
    positionPalette();
    show();
    m_input->setFocus();
}

void CommandPalette::showForFiles(const QString &root)
{
    m_mode = Mode::Files;
    m_root = root;
    m_files.clear();
    if (!root.isEmpty()) {
        QDirIterator it(root, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        int n = 0;
        while (it.hasNext() && n < 5000) {
            it.next();
            const QString p = it.filePath();
            if (p.contains(QStringLiteral("/.git/")) || p.contains(QStringLiteral("/node_modules/"))
                || p.contains(QStringLiteral("/.lazycoder/")))
                continue;
            m_files.append(p);
            ++n;
        }
    }
    m_input->setPlaceholderText(QStringLiteral("Search files by name…"));
    m_input->clear();
    refresh({});
    positionPalette();
    show();
    m_input->setFocus();
}

void CommandPalette::showForSymbols()
{
    m_mode = Mode::Symbols;
    m_input->setPlaceholderText(QStringLiteral("Go to symbol…"));
    m_input->setText(QStringLiteral("@"));
    refresh(QStringLiteral("@"));
    positionPalette();
    show();
    m_input->setFocus();
}

void CommandPalette::refresh(const QString &filter)
{
    m_list->clear();
    if (m_mode == Mode::Files) {
        QList<QPair<int, QString>> scored;
        for (const QString &f : m_files) {
            const QString rel = f.mid(m_root.size() + 1);
            const int s = fuzzy(filter, rel);
            if (s >= 0) scored.append({s, f});
        }
        std::sort(scored.begin(), scored.end(),
                  [](const auto &a, const auto &b) { return a.first > b.first; });
        for (int i = 0; i < qMin(100, scored.size()); ++i) {
            const QString full = scored[i].second;
            const QString rel = full.mid(m_root.size() + 1);
            const QFileInfo fi(full);
            auto *it = new QListWidgetItem(fi.fileName(), m_list);
            it->setData(Qt::UserRole, full);
            it->setData(Qt::UserRole + 1, fi.path() == m_root ? QString() : QFileInfo(rel).path());
            it->setData(Qt::UserRole + 2, QStringLiteral("file"));
            it->setToolTip(rel);
        }
        if (m_list->count() > 0) m_list->setCurrentRow(0);
        return;
    }
    if (m_mode == Mode::Symbols) {
        const QString q = filter.startsWith(QLatin1Char('@')) ? filter.mid(1) : filter;
        for (const QString &s : m_symbols) {
            if (fuzzy(q, s) < 0) continue;
            auto *it = new QListWidgetItem(s, m_list);
            it->setData(Qt::UserRole, s);
            it->setData(Qt::UserRole + 2, QStringLiteral("code"));
        }
        if (m_list->count() > 0) m_list->setCurrentRow(0);
        return;
    }
    QString q = filter;
    if (q.startsWith(QLatin1Char('>'))) q = q.mid(1).trimmed();
    QList<QPair<int, PaletteCommand>> scored;
    for (const auto &c : m_all) {
        const int s = q.isEmpty() ? 0 : fuzzy(q, c.title);
        if (s >= 0) scored.append({s, c});
    }
    if (!q.isEmpty()) {
        std::sort(scored.begin(), scored.end(),
                  [](const auto &a, const auto &b) { return a.first > b.first; });
    }
    for (const auto &pair : scored) {
        const auto &c = pair.second;
        const int colon = c.title.indexOf(QLatin1Char(':'));
        const QString label = colon > 0 ? c.title.mid(colon + 1).trimmed() : c.title;
        const QString category = colon > 0 ? c.title.left(colon).trimmed() : QString();
        auto *it = new QListWidgetItem(label, m_list);
        it->setData(Qt::UserRole, c.id);
        it->setData(Qt::UserRole + 1, category);
        it->setData(Qt::UserRole + 2, QStringLiteral("command"));
    }
    if (m_list->count() > 0) m_list->setCurrentRow(0);
}

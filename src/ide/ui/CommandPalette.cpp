#include "ide/ui/CommandPalette.h"
#include <QDirIterator>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QShortcut>
#include <QVBoxLayout>
#include <algorithm>

CommandPalette::CommandPalette(QWidget *parent) : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint) {
    setWindowTitle(QStringLiteral("Quick Open"));
    resize(640, 400);
    setStyleSheet(QStringLiteral(
        "QDialog { background: #1e1e24; border: 1px solid #3f3f46; border-radius: 8px; }"
        "QLineEdit { background: #26262d; border: 1px solid #3f3f46; border-radius: 6px; padding: 10px 14px; font-size: 13px; color: #f4f4f5; }"
        "QLineEdit:focus { border: 1px solid #007acc; }"
        "QListWidget { background: #1e1e24; border: none; outline: none; }"
        "QListWidget::item { padding: 8px 12px; border-radius: 5px; margin: 1px 4px; color: #e4e4e7; font-size: 13px; }"
        "QListWidget::item:selected { background: #007acc; color: #ffffff; }"
        "QListWidget::item:hover:!selected { background: #272730; }"
    ));
    auto *l = new QVBoxLayout(this);
    l->setContentsMargins(10, 10, 10, 10);
    l->setSpacing(8);
    m_input = new QLineEdit(this);
    m_input->setPlaceholderText(QStringLiteral("Type a command, filename, or symbol…"));
    m_list = new QListWidget(this);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    l->addWidget(m_input);
    l->addWidget(m_list);
    connect(m_input, &QLineEdit::textChanged, this, &CommandPalette::refresh);
    // Belt and suspenders: Escape must always dismiss, no matter which child
    // widget holds keyboard focus.
    auto *esc = new QShortcut(QKeySequence(Qt::Key_Escape), this, nullptr, nullptr,
                              Qt::WidgetWithChildrenShortcut);
    connect(esc, &QShortcut::activated, this, &CommandPalette::reject);
    connect(m_input, &QLineEdit::returnPressed, this, [this] {
        if (m_list->currentRow() >= 0)
            emit m_list->itemActivated(m_list->currentItem());
        else if (m_list->count() > 0)
            emit m_list->itemActivated(m_list->item(0));
    });
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem *it) {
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

void CommandPalette::keyPressEvent(QKeyEvent *e) {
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

void CommandPalette::positionPalette() {
    if (parentWidget()) {
        const QRect pr = parentWidget()->geometry();
        const int w = qMin(640, pr.width() - 40);
        const int h = qMin(420, pr.height() - 80);
        const int x = pr.x() + (pr.width() - w) / 2;
        const int y = pr.y() + qMax(40, pr.height() / 10);
        setGeometry(x, y, w, h);
    }
}

int CommandPalette::fuzzy(const QString &needle, const QString &hay) {
    if (needle.isEmpty()) return 0;
    int score = 0, hi = 0;
    const QString n = needle.toLower(), h = hay.toLower();
    for (const QChar c : n) {
        const int at = h.indexOf(c, hi);
        if (at < 0) return -1;
        if (at == hi) score += 2; // contiguous bonus
        else
            score += 1;
        hi = at + 1;
    }
    if (h.startsWith(n)) score += 5;
    return score;
}

void CommandPalette::setCommands(const QList<PaletteCommand> &cmds) {
    m_all = cmds;
    if (m_mode == Mode::Commands) refresh(m_input ? m_input->text() : QString());
}

void CommandPalette::showForCommands() {
    m_mode = Mode::Commands;
    m_input->clear();
    refresh({});
    positionPalette();
    show();
    m_input->setFocus();
}

void CommandPalette::showForFiles(const QString &root) {
    m_mode = Mode::Files;
    m_root = root;
    m_files.clear();
    if (!root.isEmpty()) {
        QDirIterator it(root, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        int n = 0;
        while (it.hasNext() && n < 5000) {
            it.next();
            const QString p = it.filePath();
            if (p.contains(QStringLiteral("/.git/"))) continue;
            m_files.append(p);
            ++n;
        }
    }
    m_input->clear();
    refresh({});
    positionPalette();
    show();
    m_input->setFocus();
}

void CommandPalette::showForSymbols() {
    m_mode = Mode::Symbols;
    m_input->setText(QStringLiteral("@"));
    refresh(QStringLiteral("@"));
    positionPalette();
    show();
    m_input->setFocus();
}

void CommandPalette::refresh(const QString &filter) {
    m_list->clear();
    if (m_mode == Mode::Files) {
        QList<QPair<int, QString>> scored;
        for (const QString &f : m_files) {
            const int s = fuzzy(filter, f.mid(m_root.size() + 1));
            if (s >= 0) scored.append({s, f});
        }
        std::sort(scored.begin(), scored.end(),
                  [](const auto &a, const auto &b) { return a.first > b.first; });
        for (int i = 0; i < qMin(100, scored.size()); ++i) {
            auto *it = new QListWidgetItem(scored[i].second.mid(m_root.size() + 1), m_list);
            it->setData(Qt::UserRole, scored[i].second);
        }
        return;
    }
    if (m_mode == Mode::Symbols) {
        const QString q = filter.startsWith(QLatin1Char('@')) ? filter.mid(1) : filter;
        for (const QString &s : m_symbols) {
            if (fuzzy(q, s) < 0) continue;
            auto *it = new QListWidgetItem(s, m_list);
            it->setData(Qt::UserRole, s);
        }
        return;
    }
    QString q = filter;
    if (q.startsWith(QLatin1Char('>'))) q = q.mid(1).trimmed();
    for (const auto &c : m_all) {
        if (!q.isEmpty() && fuzzy(q, c.title) < 0) continue;
        auto *it = new QListWidgetItem(c.title, m_list);
        it->setData(Qt::UserRole, c.id);
    }
}

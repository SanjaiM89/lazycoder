#include "ide/terminal/TerminalPanel.h"
#include "ide/terminal/TermTab.h"
#include "ide/ui/Icons.h"
#include "ide/ui/ThemeManager.h"
#include <QAction>
#include <QDir>
#include <QHBoxLayout>
#include <QListWidget>
#include <QMenu>
#include <QStackedWidget>

TerminalPanel::TerminalPanel(QWidget *parent, const QString &workingDirectory)
    : QWidget(parent), m_workingDirectory(workingDirectory.isEmpty() ? QDir::rootPath() : workingDirectory) {
    auto *l = new QHBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);

    // Session body: one TermTab per session, switched by the right rail.
    m_stack = new QStackedWidget(this);
    l->addWidget(m_stack, 1);

    // VS Code-style session rail on the right edge: icon + label per entry,
    // click to switch, right-click to close. The list never takes keyboard
    // focus, so typing always goes straight to the active shell.
    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("terminalSessionList"));
    m_list->setFixedWidth(158);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setCursor(Qt::PointingHandCursor);
    m_list->viewport()->setCursor(Qt::PointingHandCursor);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    auto applyListStyle = [this] {
        const ThemeManager &t = ThemeManager::instance();
        m_list->setStyleSheet(QStringLiteral(
            "QListWidget{background:%1;border:none;border-left:1px solid %2;padding:4px 0;}"
            "QListWidget::item{padding:6px 10px; margin:1px 4px; border-radius:4px; border-left:2px solid transparent; color:%3;}"
            "QListWidget::item:hover{background:%4; color:%6;}"
            "QListWidget::item:selected{background:%5; color:%6; border-left:2px solid %7;}")
            .arg(t.cssColor(ThemeKeys::terminalBackground),
                 t.cssColor(ThemeKeys::border),
                 t.cssColor(ThemeKeys::secondaryText),
                 t.cssColor(ThemeKeys::sidebarHover),
                 t.cssColor(ThemeKeys::treeSelected),
                 t.cssColor(ThemeKeys::text),
                 t.cssColor(ThemeKeys::accent)));
    };
    applyListStyle();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [applyListStyle](const QString &) { applyListStyle(); });
    l->addWidget(m_list);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < m_stack->count() && m_stack->currentIndex() != row)
            m_stack->setCurrentIndex(row);
        focusCurrentTerm();
    });
    connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        const int row = m_list->indexAt(pos).row();
        if (row < 0) return;
        m_list->setCurrentRow(row);
        QMenu menu(this);
        QAction *close = menu.addAction(QStringLiteral("Close session"));
        if (menu.exec(m_list->mapToGlobal(pos)) == close) closeSession(row);
    });

    newTerminal();
}

int TerminalPanel::count() const {
    return m_stack->count();
}

QStringList TerminalPanel::profileNames() const {
    QStringList out;
    for (const TermProfile &p : m_profiles) out.append(p.name);
    return out;
}

void TerminalPanel::newTerminal(const QString &profileName) {
    TermProfile prof = m_profiles.first();
    for (const TermProfile &p : m_profiles) {
        if (p.name == profileName) prof = p;
    }
    auto *tab = new TermTab(prof, m_workingDirectory, m_stack);
    tab->setTerminalFontSize(m_fontSize);
    tab->setTerminalFontFamily(m_fontFamily);
    tab->setScrollbackLines(m_scrollbackLines);
    for (TerminalWidget *t : tab->terms()) connect(t, &TerminalWidget::exited, this, &TerminalPanel::onTermExited);
    const int i = m_stack->addWidget(tab);
    // No shell name in the entry (user preference): the rail is only for
    // switching between sessions, like VS Code's right-side list.
    auto *item = new QListWidgetItem(iconFor(QStringLiteral("terminal")),
                                     QStringLiteral("Terminal %1").arg(m_nextTerminal++));
    item->setToolTip(QStringLiteral("Interactive %1 shell").arg(prof.name));
    m_list->insertItem(i, item);
    m_stack->setCurrentIndex(i);
    m_list->setCurrentRow(i);
    refreshSessionRail();
    emit terminalAdded();
}

void TerminalPanel::setWorkingDirectory(const QString &directory) {
    m_workingDirectory = directory.isEmpty() ? QDir::rootPath() : QDir::cleanPath(directory);
    for (int i = 0; i < m_stack->count(); ++i) {
        auto *tab = qobject_cast<TermTab *>(m_stack->widget(i));
        if (!tab) continue;
        for (TerminalWidget *terminal : tab->terms()) terminal->changeDirectory(m_workingDirectory);
    }
}

void TerminalPanel::setTerminalFontSize(int pt) {
    m_fontSize = qBound(6, pt, 32);
    for (int i = 0; i < m_stack->count(); ++i) {
        if (auto *tab = qobject_cast<TermTab *>(m_stack->widget(i))) tab->setTerminalFontSize(m_fontSize);
    }
}

void TerminalPanel::setTerminalFontFamily(const QString &family) {
    m_fontFamily = family;
    for (int i = 0; i < m_stack->count(); ++i) {
        if (auto *tab = qobject_cast<TermTab *>(m_stack->widget(i))) tab->setTerminalFontFamily(m_fontFamily);
    }
}

void TerminalPanel::setScrollbackLines(int lines) {
    m_scrollbackLines = qBound(100, lines, 200000);
    for (int i = 0; i < m_stack->count(); ++i) {
        if (auto *tab = qobject_cast<TermTab *>(m_stack->widget(i))) tab->setScrollbackLines(m_scrollbackLines);
    }
}

void TerminalPanel::splitCurrent() {
    TermTab *tab = currentTab();
    if (!tab || tab->isSplit()) return;
    tab->split();
    for (TerminalWidget *t : tab->terms()) connect(t, &TerminalWidget::exited, this, &TerminalPanel::onTermExited);
    // The split stays one switchable session: one rail entry, no renaming.
}

void TerminalPanel::killCurrent() {
    closeSession(m_stack->currentIndex());
}

void TerminalPanel::closeSession(int index) {
    if (index < 0 || index >= m_stack->count()) return;
    delete m_stack->widget(index);
    delete m_list->takeItem(index);
    refreshSessionRail();
    focusCurrentTerm();
}

void TerminalPanel::refreshSessionRail() {
    // A lone session fills the panel directly — no rail, no session chrome.
    // The right-side rail appears only once there is something to switch to.
    m_list->setVisible(m_list->count() > 1);
}

void TerminalPanel::focusCurrentTerm() {
    TermTab *tab = currentTab();
    if (!tab) return;
    const QList<TerminalWidget *> terms = tab->terms();
    if (!terms.isEmpty()) terms.first()->setFocus(Qt::OtherFocusReason);
}

void TerminalPanel::onTermExited(int code) {
    Q_UNUSED(code);
    auto *term = qobject_cast<TerminalWidget *>(sender());
    if (!term) return;
    for (int i = 0; i < m_stack->count(); ++i) {
        auto *tab = qobject_cast<TermTab *>(m_stack->widget(i));
        QListWidgetItem *item = m_list->item(i);
        if (tab && item && tab->terms().contains(term) && !item->text().endsWith(QStringLiteral("✕")))
            item->setText(item->text() + QStringLiteral(" ✕"));
    }
}

TermTab *TerminalPanel::currentTab() const {
    return qobject_cast<TermTab *>(m_stack->currentWidget());
}

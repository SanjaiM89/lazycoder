#include "ide/ui/ProblemsPanel.h"

#include "core/theme.h"
#include "ide/ui/Icons.h"
#include "ide/ui/ThemeManager.h"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

ProblemsPanel::ProblemsPanel(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("problemsPanel"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *toolbar = new QWidget(this);
    toolbar->setObjectName(QStringLiteral("problemsToolbar"));
    auto *hl = new QHBoxLayout(toolbar);
    hl->setContentsMargins(8, 4, 8, 4);
    hl->setSpacing(6);

    m_summary = new QLabel(QStringLiteral("No problems detected"), toolbar);
    m_summary->setObjectName(QStringLiteral("problemsSummary"));
    m_summary->setFont(lazycoder::uiFont(10, QFont::Medium));
    hl->addWidget(m_summary);

    hl->addStretch(1);

    m_filter = new QLineEdit(toolbar);
    m_filter->setObjectName(QStringLiteral("problemsFilter"));
    m_filter->setPlaceholderText(QStringLiteral("Filter problems…"));
    m_filter->setClearButtonEnabled(true);
    m_filter->setMaximumWidth(220);
    hl->addWidget(m_filter);

    auto *refreshBtn = new QToolButton(toolbar);
    refreshBtn->setObjectName(QStringLiteral("panelToolbarButton"));
    refreshBtn->setIcon(iconFor(QStringLiteral("refresh")));
    refreshBtn->setToolTip(QStringLiteral("Re-analyze active file"));
    refreshBtn->setCursor(Qt::PointingHandCursor);
    refreshBtn->setAutoRaise(true);
    hl->addWidget(refreshBtn);

    auto *clearBtn = new QToolButton(toolbar);
    clearBtn->setObjectName(QStringLiteral("panelToolbarButton"));
    clearBtn->setIcon(iconFor(QStringLiteral("trash")));
    clearBtn->setToolTip(QStringLiteral("Clear all problems"));
    clearBtn->setCursor(Qt::PointingHandCursor);
    clearBtn->setAutoRaise(true);
    hl->addWidget(clearBtn);

    root->addWidget(toolbar);

    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("problemsList"));
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setCursor(Qt::PointingHandCursor);
    m_list->viewport()->setCursor(Qt::PointingHandCursor);
    m_list->setUniformItemSizes(true);
    root->addWidget(m_list, 1);

    auto applyStyle = [this, toolbar] {
        const ThemeManager &t = ThemeManager::instance();
        toolbar->setStyleSheet(QStringLiteral(
            "QWidget#problemsToolbar { background:%1; border-bottom:1px solid %2; }")
            .arg(t.cssColor(ThemeKeys::sidebarBackground), t.cssColor(ThemeKeys::divider)));
        m_summary->setStyleSheet(QStringLiteral("color:%1; background:transparent;")
                                     .arg(t.cssColor(ThemeKeys::secondaryText)));
        m_list->setStyleSheet(QStringLiteral(
            "QListWidget#problemsList { background:%1; border:none; padding:2px 0; }"
            "QListWidget#problemsList::item { padding:5px 10px; border-radius:4px; margin:1px 4px; }"
            "QListWidget#problemsList::item:hover { background:%2; }"
            "QListWidget#problemsList::item:selected { background:%3; color:%4; }")
            .arg(t.cssColor(ThemeKeys::editorBackground),
                 t.cssColor(ThemeKeys::treeHover),
                 t.cssColor(ThemeKeys::treeSelected),
                 t.cssColor(ThemeKeys::text)));
    };
    applyStyle();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [applyStyle](const QString &) { applyStyle(); });

    auto openItem = [this](QListWidgetItem *it) {
        if (!it) return;
        const int i = it->data(Qt::UserRole).toInt();
        if (i >= 0 && i < m_items.size()) {
            const auto &d = m_items[i];
            emit openDiagnostic(d.file, d.line, d.column);
        }
    };
    connect(m_list, &QListWidget::itemActivated, this, openItem);
    connect(m_list, &QListWidget::itemClicked, this, openItem);
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString &) { rebuild(); });
    connect(refreshBtn, &QToolButton::clicked, this, &ProblemsPanel::reanalyzeRequested);
    connect(clearBtn, &QToolButton::clicked, this, &ProblemsPanel::clearAll);
}

void ProblemsPanel::push(const Diagnostic &d)
{
    m_items.append(d);
    rebuild();
}

void ProblemsPanel::setFileDiagnostics(const QString &file, const QList<Diagnostic> &diags)
{
    for (int i = m_items.size() - 1; i >= 0; --i) {
        if (m_items[i].file == file) m_items.removeAt(i);
    }
    m_items.append(diags);
    rebuild();
}

void ProblemsPanel::clearFile(const QString &file)
{
    bool changed = false;
    for (int i = m_items.size() - 1; i >= 0; --i) {
        if (m_items[i].file == file) {
            m_items.removeAt(i);
            changed = true;
        }
    }
    if (changed) rebuild();
}

void ProblemsPanel::rebuild()
{
    std::stable_sort(m_items.begin(), m_items.end(), [](const Diagnostic &a, const Diagnostic &b) {
        if (a.file != b.file) return a.file < b.file;
        const int sa = a.severity.toInt();
        const int sb = b.severity.toInt();
        if (sa != sb) return sa < sb;
        if (a.line != b.line) return a.line < b.line;
        return a.column < b.column;
    });

    m_list->clear();
    const QString needle = m_filter ? m_filter->text().trimmed().toLower() : QString();
    const ThemeManager &tm = ThemeManager::instance();
    int errors = 0, warnings = 0, infos = 0;

    for (int i = 0; i < m_items.size(); ++i) {
        const auto &d = m_items[i];
        const int sev = d.severity.toInt();
        if (sev == 1) ++errors;
        else if (sev == 2) ++warnings;
        else ++infos;

        const QString base = QFileInfo(d.file).fileName();
        const QString text = QStringLiteral("%1  %2  [%3:%4]  %5")
                                 .arg(sev == 1 ? QStringLiteral("✕")
                                      : sev == 2 ? QStringLiteral("▲")
                                                 : QStringLiteral("ℹ"),
                                      d.message, base,
                                      QStringLiteral("%1:%2").arg(d.line).arg(d.column),
                                      QFileInfo(d.file).path());
        if (!needle.isEmpty() && !text.toLower().contains(needle)
            && !d.file.toLower().contains(needle)) {
            continue;
        }
        auto *it = new QListWidgetItem(text, m_list);
        it->setData(Qt::UserRole, i);
        it->setToolTip(QStringLiteral("%1:%2:%3\n%4").arg(d.file).arg(d.line).arg(d.column).arg(d.message));
        it->setForeground(sev == 1 ? tm.color(ThemeKeys::error)
                          : sev == 2 ? tm.color(ThemeKeys::warning)
                                     : tm.color(ThemeKeys::information));
    }

    if (m_summary) {
        if (m_items.isEmpty()) {
            m_summary->setText(QStringLiteral("No problems detected"));
        } else {
            QStringList parts;
            if (errors > 0) parts << QStringLiteral("%1 error%2").arg(errors).arg(errors == 1 ? QString() : QStringLiteral("s"));
            if (warnings > 0) parts << QStringLiteral("%1 warning%2").arg(warnings).arg(warnings == 1 ? QString() : QStringLiteral("s"));
            if (infos > 0) parts << QStringLiteral("%1 info").arg(infos);
            m_summary->setText(parts.join(QStringLiteral(" · ")));
        }
    }
    emit countChanged(m_items.size());
}

void ProblemsPanel::clearAll()
{
    m_items.clear();
    m_list->clear();
    if (m_summary) m_summary->setText(QStringLiteral("No problems detected"));
    emit countChanged(0);
}

bool ProblemsPanel::hasErrors(const QString &file) const
{
    for (const auto &d : m_items) {
        if (d.file == file && d.severity == QStringLiteral("1")) return true;
    }
    return false;
}

int ProblemsPanel::errorCount() const
{
    int n = 0;
    for (const auto &d : m_items)
        if (d.severity == QStringLiteral("1")) ++n;
    return n;
}

int ProblemsPanel::warningCount() const
{
    int n = 0;
    for (const auto &d : m_items)
        if (d.severity == QStringLiteral("2")) ++n;
    return n;
}

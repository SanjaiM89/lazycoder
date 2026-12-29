#include "ide/ui/ProblemsPanel.h"
#include <QListWidget>
#include <QVBoxLayout>

ProblemsPanel::ProblemsPanel(QWidget *parent) : QWidget(parent) {
    auto *l = new QVBoxLayout(this);
    m_list = new QListWidget(this);
    l->addWidget(m_list);
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem *it) {
        const int i = it->data(Qt::UserRole).toInt();
        if (i >= 0 && i < m_items.size()) {
            const auto &d = m_items[i];
            emit openDiagnostic(d.file, d.line, d.column);
        }
    });
}

void ProblemsPanel::push(const Diagnostic &d) {
    m_items.append(d);
    rebuild();
}

void ProblemsPanel::setFileDiagnostics(const QString &file, const QList<Diagnostic> &diags) {
    for (int i = m_items.size() - 1; i >= 0; --i) {
        if (m_items[i].file == file) m_items.removeAt(i);
    }
    m_items.append(diags);
    rebuild();
}

void ProblemsPanel::rebuild() {
    m_list->clear();
    for (int i = 0; i < m_items.size(); ++i) {
        const auto &d = m_items[i];
        auto *it = new QListWidgetItem(
            QStringLiteral("[%1] %2:%3:%4: %5").arg(d.severity, d.file).arg(d.line).arg(d.column).arg(d.message), m_list);
        it->setData(Qt::UserRole, i);
    }
    emit countChanged(m_items.size());
}

void ProblemsPanel::clearAll() {
    m_items.clear();
    m_list->clear();
    emit countChanged(0);
}

bool ProblemsPanel::hasErrors(const QString &file) const {
    for (const auto &d : m_items) {
        if (d.file == file && d.severity == QStringLiteral("1")) return true;
    }
    return false;
}

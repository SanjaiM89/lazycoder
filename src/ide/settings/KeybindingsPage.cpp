#include "ide/settings/KeybindingsPage.h"
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QSettings>
#include <QTableWidget>
#include <QVBoxLayout>

#include "core/paths.h"

KeybindingsPage::KeybindingsPage(QWidget *parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Keyboard Shortcuts"));
    resize(520, 400);
    auto *l = new QVBoxLayout(this);
    m_table = new QTableWidget(0, 2, this);
    m_table->setHorizontalHeaderLabels({QStringLiteral("Command"), QStringLiteral("Shortcut")});
    m_table->horizontalHeader()->setStretchLastSection(true);
    l->addWidget(m_table);
    connect(m_table, &QTableWidget::cellChanged, this, [this](int row, int col) {
        if (col != 1) return;
        auto *edit = qobject_cast<QKeySequenceEdit *>(m_table->cellWidget(row, 1));
        if (!edit) return;
        const QString id = m_table->item(row, 0)->data(Qt::UserRole).toString();
        QSettings s(lazycoder::paths::userDataDir() + QStringLiteral("/ide-settings.ini"), QSettings::IniFormat);
        s.setValue(QStringLiteral("keybindings/") + id, edit->keySequence().toString());
        emit bindingChanged(id, edit->keySequence());
    });
}

void KeybindingsPage::setBindings(const QList<KeyBinding> &bindings) {
    QSettings s(lazycoder::paths::userDataDir() + QStringLiteral("/ide-settings.ini"), QSettings::IniFormat);
    m_table->blockSignals(true);
    m_table->setRowCount(bindings.size());
    for (int i = 0; i < bindings.size(); ++i) {
        const QString saved = s.value(QStringLiteral("keybindings/") + bindings[i].id).toString();
        const QKeySequence seq = saved.isEmpty() ? bindings[i].shortcut : QKeySequence(saved);
        auto *name = new QTableWidgetItem(bindings[i].title);
        name->setData(Qt::UserRole, bindings[i].id);
        name->setFlags(name->flags() & ~Qt::ItemIsEditable);
        m_table->setItem(i, 0, name);
        auto *edit = new QKeySequenceEdit(seq, m_table);
        m_table->setCellWidget(i, 1, edit);
        connect(edit, &QKeySequenceEdit::editingFinished, this, [this, edit] {
            for (int r = 0; r < m_table->rowCount(); ++r) {
                if (m_table->cellWidget(r, 1) == edit) {
                    const QString id = m_table->item(r, 0)->data(Qt::UserRole).toString();
                    QSettings st(lazycoder::paths::userDataDir() + QStringLiteral("/ide-settings.ini"), QSettings::IniFormat);
                    st.setValue(QStringLiteral("keybindings/") + id, edit->keySequence().toString());
                    emit bindingChanged(id, edit->keySequence());
                    return;
                }
            }
        });
    }
    m_table->blockSignals(false);
}

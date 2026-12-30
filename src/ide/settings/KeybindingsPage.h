#pragma once
#include <QDialog>

// Keybindings editor: lists commands + shortcuts, edit via QKeySequenceEdit,
// persisted in ide-settings.ini (keybindings/<id>).
struct KeyBinding {
    QString id;
    QString title;
    QKeySequence shortcut;
};

class KeybindingsPage : public QDialog {
    Q_OBJECT
public:
    explicit KeybindingsPage(QWidget *parent = nullptr);
    void setBindings(const QList<KeyBinding> &bindings);

signals:
    void bindingChanged(const QString &id, const QKeySequence &seq);

private:
    class QTableWidget *m_table = nullptr;
};

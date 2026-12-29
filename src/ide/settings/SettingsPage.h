#pragma once
#include <QDialog>

class SettingsPage : public QDialog {
    Q_OBJECT
public:
    explicit SettingsPage(class AppSettings *settings, QWidget *parent = nullptr);

private slots:
    void apply();
    void refreshAutoSaveHint();

private:
    AppSettings *m_settings;
    class QListWidget *m_nav = nullptr;
    class QStackedWidget *m_stack = nullptr;
    class QSpinBox *m_font = nullptr;
    class QSpinBox *m_indent = nullptr;
    class QComboBox *m_theme = nullptr;
    class QComboBox *m_autosave = nullptr;
    class QSpinBox *m_delay = nullptr;
    class QCheckBox *m_workspaceOnly = nullptr;
    class QCheckBox *m_whenNoErrors = nullptr;
    class QLabel *m_hint = nullptr;
};

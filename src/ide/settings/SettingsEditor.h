#pragma once
#include <QHash>
#include <QPointer>
#include <QStringList>
#include <QVariant>
#include <QVector>
#include <QWidget>
#include <functional>

class AppSettings;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;

// VS Code-style embedded Settings editor. Every row is backed by AppSettings
// and emits settingChanged() so IdePage can apply the preference live.
struct SettingDef {
    enum Type { Bool, Int, String, Enum };
    QString id;
    QString title;
    QString description;
    QString category;
    QString subcategory;
    Type type = Bool;
    QVariant defaultValue;
    QStringList options;
    QStringList optionLabels;
    int min = 0;
    int max = 100;
    int step = 1;
    QString suffix;
    bool common = false;
    QStringList tags;
    std::function<QVariant(AppSettings *)> getter;
    std::function<void(AppSettings *, const QVariant &)> setter;
};

class SettingsEditor : public QWidget {
    Q_OBJECT
public:
    explicit SettingsEditor(AppSettings *settings, QWidget *parent = nullptr);

    const QVector<SettingDef> &definitions() const { return m_defs; }
    QStringList settingIds() const;
    QVariant value(const QString &id) const;
    bool setValue(const QString &id, const QVariant &value);
    bool resetValue(const QString &id);
    QStringList categories() const;
    QString currentCategory() const;
    void selectCategory(const QString &category);
    void focusSearch();
    void setAccountInfo(const QString &name, const QString &detail, bool signedIn);
    void setWorkspace(const QString &root);
    void retheme();
    void refresh();

    // Test/diagnostic accessors.
    QString searchText() const;
    void setSearchText(const QString &text);
    QString jsonText() const;
    bool applyJsonText(const QString &text, QString *error = nullptr);

signals:
    void settingChanged(const QString &id, const QVariant &value);
    void signInRequested();
    void signOutRequested();
    void agentSettingsRequested();
    void openKeybindingsRequested();
    void workspaceTrustChanged(const QString &path, bool trusted);

private:
    struct RowRefs {
        QString id;
        QPointer<QWidget> control;
        QPointer<QLabel> dot;
        QPointer<QToolButton> reset;
    };

    void buildCatalog();
    void buildUi();
    void buildHeader();
    void rebuildContent();
    void buildSettingsList(const QVector<int> &indices);
    void buildAccountPage();
    QWidget *buildRow(int index);
    void commitValue(int index, const QVariant &value);
    void refreshRowModified(const QString &id);
    void updateAccountUi();
    void refreshAccountPageIfNeeded();
    QString categoryDisplayName(const QString &key) const;
    QString categoryKeyForDisplay(const QString &display) const;
    QVector<int> filteredIndices() const;
    int indexForId(const QString &id) const;
    void showJsonView(bool show);
    void refreshJsonText();
    void syncNow();
    void clearLayout(QLayout *layout);

    AppSettings *m_settings = nullptr;
    QVector<SettingDef> m_defs;
    QHash<QString, int> m_indexById;
    QHash<QString, RowRefs> m_rows;

    QLineEdit *m_search = nullptr;
    QListWidget *m_categories = nullptr;
    QStackedWidget *m_rightStack = nullptr;
    QScrollArea *m_scroll = nullptr;
    QWidget *m_content = nullptr;
    QVBoxLayout *m_contentLayout = nullptr;
    QWidget *m_jsonPage = nullptr;
    class QPlainTextEdit *m_jsonEdit = nullptr;
    QLabel *m_jsonStatus = nullptr;
    QToolButton *m_keyButton = nullptr;
    QToolButton *m_jsonButton = nullptr;
    QLabel *m_searchStatus = nullptr;

    QString m_category = QStringLiteral("commonlyUsed");
    QString m_accountName;
    QString m_accountDetail;
    bool m_accountSignedIn = false;
    QString m_workspaceRoot;

    QPointer<QWidget> m_accountPage;
    QPointer<QLabel> m_accountAvatar;
    QPointer<QLabel> m_accountNameLabel;
    QPointer<QLabel> m_accountDetailLabel;
    QPointer<QPushButton> m_accountActionButton;
    QPointer<QPushButton> m_accountSignOutButton;
    QPointer<QLabel> m_accountStatus;
    QPointer<QLabel> m_syncStatus;
    QPointer<QLabel> m_trustStatus;
    QPointer<QPushButton> m_trustButton;
};

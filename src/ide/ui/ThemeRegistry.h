#pragma once
#include "ide/ui/ThemeDefinition.h"
#include <QVector>

// LazyCoder-native theme registry. The IDE follows the desktop theme tokens
// (charcoal dark / charcoal light, including custom backdrop accents) rather
// than shipping a second palette picker.
class ThemeRegistry {
public:
    static ThemeRegistry &instance();

    QVector<ThemeDefinition> all() const;
    ThemeDefinition byId(const QString &id) const;
    bool contains(const QString &id) const { return byId(id).valid(); }
    static QString defaultId() { return QStringLiteral("lazycoder-dark"); }

    QStringList families() const;
    QVector<ThemeDefinition> inFamily(const QString &family) const;

    void loadFrom(const QString &directory);
    QStringList loadedFiles() const { return m_loadedFiles; }
    bool registerUserTheme(const ThemeDefinition &theme);

    static QString userThemeDirectory();
    static bool validate(const ThemeDefinition &theme, QStringList *missing = nullptr);

    static ThemeDefinition fromLazyCoder(bool dark);

private:
    ThemeRegistry() = default;
    QStringList m_loadedFiles;
    QVector<ThemeDefinition> m_userThemes;
};

#pragma once
#include "ide/ui/ThemeDefinition.h"

#include <QHash>
#include <QObject>
#include <QString>

class QPalette;

// IDE-side theme facade. It follows the LazyCoder desktop ThemeManager so the
// ported workbench uses the same charcoal surfaces, amber highlight, Inter
// typography and radii as the rest of the app instead of a second palette.
class ThemeManager : public QObject {
    Q_OBJECT
public:
    static ThemeManager &instance();

    void setTheme(const QString &id);
    QString themeId() const { return m_active.id; }
    const ThemeDefinition &theme() const { return m_active; }
    QColor color(const QString &key) const;
    // CSS color string preserving alpha (rgba(...) when translucent, #rrggbb otherwise).
    static QString cssColor(const QColor &c);
    QString cssColor(const QString &key) const;
    template <typename T>
    T value(const QString &key) const {
        return static_cast<T>(color(key));
    }
    bool isDark() const { return m_active.isDark(); }
    bool isHighContrast() const { return false; }
    bool isMono() const { return false; }

    QPalette palette() const;
    QString styleSheet(int uiDelta = 0) const;
    QString styleSheetFor(const QString &objectName, int uiDelta = 0) const;
    QColor terminalColor(int index) const;
    void loadUserThemes();
    void refresh(int uiDelta = 0);
    void syncFromDesktop();

Q_SIGNALS:
    void themeChanged(const QString &id);

private:
    explicit ThemeManager(QObject *parent = nullptr);
    ThemeDefinition m_active;
    mutable QHash<QString, QString> m_sheetCache;
};

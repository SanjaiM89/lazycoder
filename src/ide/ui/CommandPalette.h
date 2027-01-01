#pragma once
#include <QDialog>
#include <QString>
#include <functional>

struct PaletteCommand {
    QString id;
    QString title;
    std::function<void()> run;
};

// Quick Open: `>` commands, `@` symbols in current file, else files under root.
// Ctrl+P files, Ctrl+Shift+O symbols, Ctrl+Shift+P commands.
class CommandPalette : public QDialog {
    Q_OBJECT
public:
    enum class Mode { Commands, Files, Symbols };
    explicit CommandPalette(QWidget *parent = nullptr);
    void setCommands(const QList<PaletteCommand> &cmds);
    void setFiles(const QStringList &files) { m_files = files; }
    void setSymbols(const QStringList &symbols) { m_symbols = symbols; }
    void showForCommands();
    void showForFiles(const QString &root);
    void showForSymbols();

signals:
    void openFilePicked(const QString &path);
    void symbolPicked(const QString &symbol);

protected:
    void keyPressEvent(QKeyEvent *e) override;
    void paintEvent(QPaintEvent *e) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void positionPalette();
    void refresh(const QString &filter);
    // Subsequence fuzzy score (higher = better); -1 = no match.
    static int fuzzy(const QString &needle, const QString &hay);

    Mode m_mode = Mode::Commands;
    QString m_root;
    QList<PaletteCommand> m_all;
    QStringList m_files;
    QStringList m_symbols;
    class QLineEdit *m_input = nullptr;
    class QListWidget *m_list = nullptr;
};

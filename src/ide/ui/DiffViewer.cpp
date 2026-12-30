#include "ide/ui/DiffViewer.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include <QHBoxLayout>
#include <QSet>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>

DiffViewer::DiffViewer(QWidget *parent) : QWidget(parent) {
    auto *l = new QHBoxLayout(this);
    m_left = new CodeEditor({}, this);
    m_right = new CodeEditor({}, this);
    m_left->setReadOnly(true);
    m_right->setReadOnly(true);
    m_left->setMinimapVisible(false);
    m_right->setMinimapVisible(false);
    l->addWidget(m_left);
    l->addWidget(m_right);
}

void DiffViewer::setTexts(const QString &left, const QString &right, const QString &leftTitle,
                          const QString &rightTitle) {
    Q_UNUSED(leftTitle);
    Q_UNUSED(rightTitle);
    m_left->setPlainText(left);
    m_right->setPlainText(right);
    const QStringList a = left.split(QLatin1Char('\n'));
    const QStringList b = right.split(QLatin1Char('\n'));
    // Differing-line highlight: lines present on one side but not the other.
    QSet<QString> setB(b.begin(), b.end());
    QSet<QString> setA(a.begin(), a.end());
    // Diff tints come from the theme so they sit with the rest of the palette.
    QTextCharFormat removed;
    removed.setBackground(ThemeManager::instance().color(ThemeKeys::diffRemovedBackground));
    QTextCharFormat added;
    added.setBackground(ThemeManager::instance().color(ThemeKeys::diffAddedBackground));
    QList<QTextEdit::ExtraSelection> selL, selR;
    for (int i = 0; i < a.size(); ++i) {
        if (!setB.contains(a[i])) {
            QTextEdit::ExtraSelection s;
            s.cursor = QTextCursor(m_left->document()->findBlockByNumber(i));
            s.format = removed;
            s.format.setProperty(QTextFormat::FullWidthSelection, true);
            selL.append(s);
        }
    }
    for (int i = 0; i < b.size(); ++i) {
        if (!setA.contains(b[i])) {
            QTextEdit::ExtraSelection s;
            s.cursor = QTextCursor(m_right->document()->findBlockByNumber(i));
            s.format = added;
            s.format.setProperty(QTextFormat::FullWidthSelection, true);
            selR.append(s);
        }
    }
    m_left->setExtraSelections(selL);
    m_right->setExtraSelections(selR);
}

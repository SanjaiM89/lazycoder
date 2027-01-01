#include "ide/ui/FindReplaceBar.h"

#include "ide/ui/CodeEditor.h"
#include "ide/ui/Icons.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTextBlock>
#include <QTextDocument>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

QString plainSelection(const QTextCursor &cursor)
{
    QString text = cursor.selectedText();
    text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
    return text;
}

QString expandReplacement(const QString &replacement, const QRegularExpressionMatch &match)
{
    QString out;
    out.reserve(replacement.size() + 16);
    for (int i = 0; i < replacement.size(); ++i) {
        const QChar ch = replacement.at(i);
        if (ch == QLatin1Char('$')) {
            if (i + 1 < replacement.size() && replacement.at(i + 1) == QLatin1Char('$')) {
                out.append(QLatin1Char('$'));
                ++i;
                continue;
            }
            int j = i + 1;
            bool braced = false;
            if (j < replacement.size() && replacement.at(j) == QLatin1Char('{')) {
                braced = true;
                ++j;
            }
            int num = -1;
            while (j < replacement.size() && replacement.at(j).isDigit()) {
                num = (num < 0 ? 0 : num * 10) + replacement.at(j).digitValue();
                ++j;
            }
            if (num >= 0 && (!braced || (j < replacement.size() && replacement.at(j) == QLatin1Char('}')))) {
                if (braced) ++j;
                if (num <= match.lastCapturedIndex()) out.append(match.captured(num));
                i = j - 1;
                continue;
            }
        } else if (ch == QLatin1Char('\\') && i + 1 < replacement.size()
                   && replacement.at(i + 1).isDigit()) {
            int j = i + 1;
            int num = 0;
            while (j < replacement.size() && replacement.at(j).isDigit()) {
                num = num * 10 + replacement.at(j).digitValue();
                ++j;
            }
            if (num <= match.lastCapturedIndex()) out.append(match.captured(num));
            i = j - 1;
            continue;
        }
        out.append(ch);
    }
    return out;
}

} // namespace

FindReplaceBar::FindReplaceBar(CodeEditor *editor)
    : QFrame(editor), m_editor(editor) {
    setObjectName(QStringLiteral("findReplaceBar"));
    setAttribute(Qt::WA_StyledBackground, true);
    setFrameShape(QFrame::NoFrame);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setMinimumWidth(300);
    setFixedWidth(404);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);

    auto *findRow = new QHBoxLayout();
    findRow->setContentsMargins(0, 0, 0, 0);
    findRow->setSpacing(3);

    m_toggleReplace = new QToolButton(this);
    m_toggleReplace->setObjectName(QStringLiteral("findToggleReplaceButton"));
    m_toggleReplace->setCheckable(true);
    m_toggleReplace->setToolTip(QStringLiteral("Toggle Replace"));
    m_toggleReplace->setFixedSize(24, 24);
    findRow->addWidget(m_toggleReplace);

    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("findSearchEdit"));
    m_search->setPlaceholderText(QStringLiteral("Find"));
    m_search->setClearButtonEnabled(true);
    m_search->setMinimumWidth(120);
    findRow->addWidget(m_search, 1);

    m_count = new QLabel(this);
    m_count->setObjectName(QStringLiteral("findCountLabel"));
    m_count->setMinimumWidth(60);
    m_count->setAlignment(Qt::AlignCenter);
    findRow->addWidget(m_count);

    m_prev = new QToolButton(this);
    m_prev->setObjectName(QStringLiteral("findPrevButton"));
    m_prev->setToolTip(QStringLiteral("Previous Match (Shift+F3)"));
    m_prev->setFixedSize(24, 24);
    findRow->addWidget(m_prev);

    m_next = new QToolButton(this);
    m_next->setObjectName(QStringLiteral("findNextButton"));
    m_next->setToolTip(QStringLiteral("Next Match (F3)"));
    m_next->setFixedSize(24, 24);
    findRow->addWidget(m_next);

    m_case = new QToolButton(this);
    m_case->setObjectName(QStringLiteral("findCaseButton"));
    m_case->setText(QStringLiteral("Aa"));
    m_case->setCheckable(true);
    m_case->setToolTip(QStringLiteral("Match Case"));
    m_case->setFixedSize(26, 24);
    findRow->addWidget(m_case);

    m_word = new QToolButton(this);
    m_word->setObjectName(QStringLiteral("findWordButton"));
    m_word->setText(QStringLiteral("ab"));
    m_word->setCheckable(true);
    m_word->setToolTip(QStringLiteral("Match Whole Word"));
    m_word->setFixedSize(26, 24);
    findRow->addWidget(m_word);

    m_regex = new QToolButton(this);
    m_regex->setObjectName(QStringLiteral("findRegexButton"));
    m_regex->setText(QStringLiteral(".*"));
    m_regex->setCheckable(true);
    m_regex->setToolTip(QStringLiteral("Use Regular Expression"));
    m_regex->setFixedSize(26, 24);
    findRow->addWidget(m_regex);

    m_close = new QToolButton(this);
    m_close->setObjectName(QStringLiteral("findCloseButton"));
    m_close->setToolTip(QStringLiteral("Close (Escape)"));
    m_close->setFixedSize(24, 24);
    findRow->addWidget(m_close);
    root->addLayout(findRow);

    m_replaceRow = new QWidget(this);
    m_replaceRow->setObjectName(QStringLiteral("findReplaceRow"));
    auto *replaceRow = new QHBoxLayout(m_replaceRow);
    replaceRow->setContentsMargins(28, 0, 0, 0);
    replaceRow->setSpacing(3);
    m_replace = new QLineEdit(m_replaceRow);
    m_replace->setObjectName(QStringLiteral("findReplaceEdit"));
    m_replace->setPlaceholderText(QStringLiteral("Replace"));
    m_replace->setClearButtonEnabled(true);
    replaceRow->addWidget(m_replace, 1);
    m_replaceButton = new QPushButton(QStringLiteral("Replace"), m_replaceRow);
    m_replaceButton->setObjectName(QStringLiteral("findReplaceButton"));
    m_replaceButton->setToolTip(QStringLiteral("Replace"));
    replaceRow->addWidget(m_replaceButton);
    m_replaceAllButton = new QPushButton(QStringLiteral("Replace All"), m_replaceRow);
    m_replaceAllButton->setObjectName(QStringLiteral("findReplaceAllButton"));
    m_replaceAllButton->setToolTip(QStringLiteral("Replace All"));
    replaceRow->addWidget(m_replaceAllButton);
    m_replaceRow->hide();
    root->addWidget(m_replaceRow);

    m_search->installEventFilter(this);
    m_replace->installEventFilter(this);

    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &) {
        if (isVisible()) refreshSearch(true);
    });
    connect(m_toggleReplace, &QToolButton::toggled, this, &FindReplaceBar::setReplaceVisible);
    connect(m_prev, &QToolButton::clicked, this, &FindReplaceBar::findPrevious);
    connect(m_next, &QToolButton::clicked, this, &FindReplaceBar::findNext);
    connect(m_close, &QToolButton::clicked, this, &FindReplaceBar::closeBar);
    connect(m_case, &QToolButton::toggled, this, [this](bool) { if (isVisible()) refreshSearch(true); });
    connect(m_word, &QToolButton::toggled, this, [this](bool) { if (isVisible()) refreshSearch(true); });
    connect(m_regex, &QToolButton::toggled, this, [this](bool) { if (isVisible()) refreshSearch(true); });
    connect(m_replaceButton, &QPushButton::clicked, this, &FindReplaceBar::replaceCurrent);
    connect(m_replaceAllButton, &QPushButton::clicked, this, &FindReplaceBar::replaceAll);
    connect(m_editor->document(), &QTextDocument::contentsChanged, this, [this] {
        if (m_replacing || !isVisible()) return;
        refreshSearch(false);
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](const QString &) {
        applyTheme();
    });

    applyTheme();
}

void FindReplaceBar::applyTheme()
{
    const ThemeManager &t = ThemeManager::instance();
    const QColor panel = t.color(ThemeKeys::menuBackground);
    const QColor border = t.color(ThemeKeys::border);
    const QColor inputBg = t.color(ThemeKeys::inputBackground);
    const QColor inputFg = t.color(ThemeKeys::inputForeground);
    const QColor inputBorder = t.color(ThemeKeys::inputBorder);
    const QColor accent = t.color(ThemeKeys::accent);
    const QColor accentFg = t.color(ThemeKeys::accentForeground);
    const QColor hover = t.color(ThemeKeys::buttonHover);
    const QColor muted = t.color(ThemeKeys::secondaryText);
    setStyleSheet(QStringLiteral(
        "QFrame#findReplaceBar { background:%1; border:1px solid %2; border-radius:8px; }"
        "QLineEdit { background:%3; color:%4; border:1px solid %5; border-radius:4px;"
        " padding:4px 8px; min-height:22px; selection-background-color:%6;"
        " selection-color:%7; }"
        "QLineEdit:focus { border-color:%6; }"
        "QToolButton { background:transparent; color:%4; border:1px solid transparent;"
        " border-radius:4px; padding:0; }"
        "QToolButton:hover { background:%8; }"
        "QToolButton:checked { background:%6; color:%7; }"
        "QPushButton { background:transparent; color:%4; border:1px solid %5;"
        " border-radius:4px; padding:4px 10px; }"
        "QPushButton:hover { background:%8; }"
        "QLabel#findCountLabel { color:%9; }")
        .arg(ThemeManager::cssColor(panel), ThemeManager::cssColor(border),
             ThemeManager::cssColor(inputBg), ThemeManager::cssColor(inputFg),
             ThemeManager::cssColor(inputBorder), ThemeManager::cssColor(accent),
             ThemeManager::cssColor(accentFg), ThemeManager::cssColor(hover),
             ThemeManager::cssColor(muted)));
    if (m_toggleReplace) {
        m_toggleReplace->setIcon(iconFor(m_replaceRow && m_replaceRow->isVisible()
                                             ? QStringLiteral("chevron-down")
                                             : QStringLiteral("chevron-right")));
        m_toggleReplace->setIconSize(QSize(14, 14));
    }
    if (m_prev) {
        m_prev->setIcon(iconFor(QStringLiteral("chevron-up")));
        m_prev->setIconSize(QSize(14, 14));
    }
    if (m_next) {
        m_next->setIcon(iconFor(QStringLiteral("chevron-down")));
        m_next->setIconSize(QSize(14, 14));
    }
    if (m_close) {
        m_close->setIcon(iconFor(QStringLiteral("close")));
        m_close->setIconSize(QSize(14, 14));
    }
}

void FindReplaceBar::open(bool showReplace)
{
    setReplaceVisible(showReplace);
    if (m_editor && m_search->text().isEmpty() && m_editor->seedFindFromSelection()) {
        const QTextCursor tc = m_editor->textCursor();
        if (tc.hasSelection()) {
            const QString selected = plainSelection(tc);
            if (!selected.isEmpty() && !selected.contains(QLatin1Char('\n'))
                && selected.size() <= 200) {
                m_search->setText(selected);
            }
        }
    }
    show();
    raise();
    m_search->setFocus(Qt::OtherFocusReason);
    m_search->selectAll();
    refreshSearch(true);
    emit layoutChanged();
}

void FindReplaceBar::closeBar()
{
    if (!isVisible()) return;
    hide();
    emit closed();
}

void FindReplaceBar::focusSearch()
{
    m_search->setFocus(Qt::OtherFocusReason);
    m_search->selectAll();
}

QString FindReplaceBar::searchText() const
{
    return m_search ? m_search->text() : QString();
}

void FindReplaceBar::setSearchText(const QString &text)
{
    if (!m_search) return;
    m_search->setText(text);
    if (isVisible()) refreshSearch(true);
}

bool FindReplaceBar::replaceVisible() const
{
    return m_replaceRow && m_replaceRow->isVisible();
}

void FindReplaceBar::setReplaceVisible(bool visible)
{
    if (!m_replaceRow) return;
    if (m_toggleReplace && m_toggleReplace->isChecked() != visible) {
        QSignalBlocker blocker(m_toggleReplace);
        m_toggleReplace->setChecked(visible);
    }
    m_replaceRow->setVisible(visible);
    if (m_toggleReplace) {
        m_toggleReplace->setIcon(iconFor(visible ? QStringLiteral("chevron-down")
                                                 : QStringLiteral("chevron-right")));
        m_toggleReplace->setIconSize(QSize(14, 14));
    }
    adjustSize();
    emit layoutChanged();
}

QRegularExpression FindReplaceBar::buildPattern() const
{
    const QString query = m_search ? m_search->text() : QString();
    if (query.isEmpty()) return QRegularExpression();
    QString expr = m_regex && m_regex->isChecked() ? query : QRegularExpression::escape(query);
    if (m_word && m_word->isChecked()) expr = QStringLiteral("\\b(?:%1)\\b").arg(expr);
    QRegularExpression::PatternOptions options = QRegularExpression::UseUnicodePropertiesOption;
    if (!m_case || !m_case->isChecked()) options |= QRegularExpression::CaseInsensitiveOption;
    if (m_regex && m_regex->isChecked()) options |= QRegularExpression::MultilineOption;
    return QRegularExpression(expr, options);
}

void FindReplaceBar::collectMatches()
{
    m_matches.clear();
    m_regexValid = true;
    if (!m_editor || !m_search || m_search->text().isEmpty()) return;
    const QRegularExpression pattern = buildPattern();
    if (!pattern.isValid()) {
        m_regexValid = false;
        return;
    }
    QTextDocument *doc = m_editor->document();
    const int max = doc->characterCount();
    QTextDocument::FindFlags flags;
    if (m_case && m_case->isChecked()) flags |= QTextDocument::FindCaseSensitively;
    int from = 0;
    while (from < max && m_matches.size() < 20000) {
        const QTextCursor found = doc->find(pattern, from, flags);
        if (found.isNull() || !found.hasSelection()) break;
        const int start = found.selectionStart();
        const int end = found.selectionEnd();
        if (end <= start) {
            from = start + 1;
            continue;
        }
        m_matches.append(found);
        from = end;
    }
}

void FindReplaceBar::chooseCurrentFromEditor()
{
    if (m_matches.isEmpty() || !m_editor) {
        m_current = -1;
        return;
    }
    const QTextCursor tc = m_editor->textCursor();
    const int selStart = tc.selectionStart();
    const int selEnd = tc.selectionEnd();
    for (int i = 0; i < m_matches.size(); ++i) {
        if (m_matches.at(i).selectionStart() == selStart
            && m_matches.at(i).selectionEnd() == selEnd) {
            m_current = i;
            return;
        }
    }
    int firstAfter = -1;
    for (int i = 0; i < m_matches.size(); ++i) {
        if (m_matches.at(i).selectionStart() >= selStart) {
            firstAfter = i;
            break;
        }
    }
    if (firstAfter >= 0) {
        m_current = firstAfter;
    } else if (!m_editor || m_editor->findLoopEnabled()) {
        m_current = 0;
    } else {
        m_current = -1;
    }
}

void FindReplaceBar::selectCurrent()
{
    if (!m_editor) return;
    if (m_current < 0 || m_current >= m_matches.size()) return;
    m_editor->setTextCursor(m_matches.at(m_current));
    m_editor->ensureCursorVisible();
}

void FindReplaceBar::updateCountLabel()
{
    if (!m_count || !m_search) return;
    if (m_search->text().isEmpty()) {
        m_count->clear();
        m_count->setToolTip(QString());
        return;
    }
    if (!m_regexValid) {
        m_count->setText(QStringLiteral("Invalid"));
        m_count->setToolTip(QStringLiteral("Invalid regular expression"));
        return;
    }
    if (m_matches.isEmpty()) {
        m_count->setText(QStringLiteral("No results"));
        m_count->setToolTip(QString());
        return;
    }
    m_count->setText(QStringLiteral("%1 of %2")
                         .arg(m_current >= 0 ? m_current + 1 : 0)
                         .arg(m_matches.size()));
    m_count->setToolTip(QString());
}

void FindReplaceBar::updateHighlights()
{
    if (!m_editor) return;
    if (!isVisible() || m_search->text().isEmpty() || !m_regexValid) {
        m_editor->clearFindHighlights();
        return;
    }
    m_editor->setFindHighlights(m_matches, m_current);
}

void FindReplaceBar::refreshSearch(bool moveSelection)
{
    if (!m_editor || !m_search) return;
    collectMatches();
    chooseCurrentFromEditor();
    if (moveSelection && m_current >= 0) selectCurrent();
    updateCountLabel();
    updateHighlights();
}

void FindReplaceBar::findNext()
{
    if (!m_editor || !m_search || m_search->text().isEmpty()) return;
    if (m_matches.isEmpty() || !m_regexValid) refreshSearch(true);
    if (m_matches.isEmpty()) return;
    if (m_current < 0) {
        chooseCurrentFromEditor();
        if (m_current < 0 && m_editor->findLoopEnabled()) m_current = 0;
    } else if (m_current + 1 < m_matches.size()) {
        ++m_current;
    } else if (m_editor->findLoopEnabled()) {
        m_current = 0;
    } else {
        return;
    }
    if (m_current >= 0) selectCurrent();
    updateCountLabel();
    updateHighlights();
}

void FindReplaceBar::findPrevious()
{
    if (!m_editor || !m_search || m_search->text().isEmpty()) return;
    if (m_matches.isEmpty() || !m_regexValid) refreshSearch(false);
    if (m_matches.isEmpty()) return;
    if (m_current < 0) {
        m_current = m_editor->findLoopEnabled() ? m_matches.size() - 1 : -1;
        if (m_current < 0) {
            const int anchor = m_editor->textCursor().selectionStart();
            for (int i = m_matches.size() - 1; i >= 0; --i) {
                if (m_matches.at(i).selectionStart() < anchor) {
                    m_current = i;
                    break;
                }
            }
        }
    } else if (m_current > 0) {
        --m_current;
    } else if (m_editor->findLoopEnabled()) {
        m_current = m_matches.size() - 1;
    } else {
        return;
    }
    if (m_current >= 0) selectCurrent();
    updateCountLabel();
    updateHighlights();
}

QString FindReplaceBar::replacementForText(const QString &selected,
                                           const QRegularExpression &pattern) const
{
    const QString tmpl = m_replace ? m_replace->text() : QString();
    if (!m_regex || !m_regex->isChecked()) return tmpl;
    const QRegularExpressionMatch match = pattern.match(selected);
    if (!match.hasMatch() || match.capturedStart() != 0 || match.capturedLength() != selected.size())
        return tmpl;
    return expandReplacement(tmpl, match);
}

void FindReplaceBar::replaceCurrent()
{
    if (!m_editor || !m_search || m_search->text().isEmpty()) return;
    if (m_matches.isEmpty() || !m_regexValid) refreshSearch(true);
    if (m_matches.isEmpty() || m_current < 0 || m_current >= m_matches.size()) return;
    const QRegularExpression pattern = buildPattern();
    if (!pattern.isValid()) return;
    QTextCursor target = m_matches.at(m_current);
    const QString replacement = replacementForText(plainSelection(target), pattern);
    const int after = target.selectionStart() + replacement.size();
    m_replacing = true;
    QTextCursor edit(target);
    edit.beginEditBlock();
    edit.insertText(replacement);
    edit.endEditBlock();
    m_replacing = false;
    m_matches.clear();
    QTextCursor next(m_editor->document());
    next.setPosition(qBound(0, after, m_editor->document()->characterCount() - 1));
    m_editor->setTextCursor(next);
    refreshSearch(true);
}

void FindReplaceBar::replaceAll()
{
    if (!m_editor || !m_search || m_search->text().isEmpty()) return;
    const QRegularExpression pattern = buildPattern();
    if (!pattern.isValid()) {
        m_regexValid = false;
        updateCountLabel();
        updateHighlights();
        return;
    }
    collectMatches();
    if (m_matches.isEmpty()) {
        updateCountLabel();
        updateHighlights();
        return;
    }
    struct Target {
        int start;
        int end;
        QString selected;
    };
    QList<Target> targets;
    targets.reserve(m_matches.size());
    for (const QTextCursor &cursor : m_matches)
        targets.append({cursor.selectionStart(), cursor.selectionEnd(), plainSelection(cursor)});
    QTextDocument *doc = m_editor->document();
    m_replacing = true;
    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (int i = targets.size() - 1; i >= 0; --i) {
        const Target &target = targets.at(i);
        QTextCursor cursor(doc);
        cursor.setPosition(target.start);
        cursor.setPosition(target.end, QTextCursor::KeepAnchor);
        cursor.insertText(replacementForText(target.selected, pattern));
    }
    edit.endEditBlock();
    m_replacing = false;
    m_matches.clear();
    refreshSearch(true);
}

bool FindReplaceBar::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::KeyPress && (watched == m_search || watched == m_replace)) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape) {
            closeBar();
            return true;
        }
        if (key->key() == Qt::Key_F3) {
            if (key->modifiers() & Qt::ShiftModifier) findPrevious();
            else findNext();
            return true;
        }
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            if (watched == m_replace) {
                if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) replaceAll();
                else replaceCurrent();
            } else if (key->modifiers() & Qt::ShiftModifier) {
                findPrevious();
            } else {
                findNext();
            }
            return true;
        }
    }
    return QFrame::eventFilter(watched, event);
}

void FindReplaceBar::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        closeBar();
        event->accept();
        return;
    }
    QFrame::keyPressEvent(event);
}

#include "ide/terminal/TermTab.h"
#include <QSplitter>
#include <QVBoxLayout>
#include <QDir>

TermTab::TermTab(const TermProfile &profile, const QString &workingDirectory, QWidget *parent)
    : QWidget(parent), m_profile(profile), m_workingDirectory(workingDirectory.isEmpty() ? QDir::rootPath() : workingDirectory) {
    auto *l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    m_splitter = new QSplitter(Qt::Horizontal, this);
    auto *term = new TerminalWidget(m_splitter);
    term->setProfile(profile);
    term->setWorkingDirectory(m_workingDirectory);
    term->restart();
    m_splitter->addWidget(term);
    applyToTerms();
    l->addWidget(m_splitter);
}

void TermTab::applyToTerms() {
    for (TerminalWidget *t : terms()) {
        t->setTerminalFontSize(m_fontSize);
        t->setTerminalFontFamily(m_fontFamily);
        t->setScrollbackLines(m_scrollbackLines);
    }
}

void TermTab::setTerminalFontSize(int pt) {
    m_fontSize = qBound(6, pt, 32);
    applyToTerms();
}

void TermTab::setTerminalFontFamily(const QString &family) {
    m_fontFamily = family;
    applyToTerms();
}

void TermTab::setScrollbackLines(int lines) {
    m_scrollbackLines = qBound(100, lines, 200000);
    applyToTerms();
}

QList<TerminalWidget *> TermTab::terms() const {
    QList<TerminalWidget *> out;
    for (int i = 0; i < m_splitter->count(); ++i) {
        if (auto *t = qobject_cast<TerminalWidget *>(m_splitter->widget(i))) out.append(t);
    }
    return out;
}

void TermTab::split() {
    if (m_split) return;
    m_split = true;
    auto *term = new TerminalWidget(m_splitter);
    term->setProfile(m_profile);
    term->setWorkingDirectory(m_workingDirectory);
    term->restart();
    m_splitter->addWidget(term);
    applyToTerms();
    m_splitter->setSizes({m_splitter->width() / 2, m_splitter->width() / 2});
}

QString TermTab::title() const {
    return m_split ? m_profile.name + QStringLiteral(" + ") + m_profile.name : m_profile.name;
}

#include "ide/ui/TimelinePanel.h"
#include "ide/core/ChildEnv.h"
#include "core/theme.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include <QProcess>
#include <QPushButton>
#include <QShowEvent>
#include <QTextBrowser>
#include <QVBoxLayout>

TimelinePanel::TimelinePanel(QWidget *parent) : QWidget(parent) {
    auto *l = new QVBoxLayout(this);
    m_browser = new QTextBrowser(this);
    m_browser->setOpenExternalLinks(false);
    m_browser->setReadOnly(true);
    QFont font = lazycoder::codeFont(11);
    font.setStyleHint(QFont::Monospace);
    font.setPointSize(11);
    m_browser->setFont(font);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](const QString &) { refresh(); });
    auto *refr = new QPushButton(QStringLiteral("Refresh"), this);
    l->addWidget(m_browser, 1);
    l->addWidget(refr);
    connect(refr, &QPushButton::clicked, this, &TimelinePanel::refresh);
}

QString TimelinePanel::graphLineHtml(const QString &line, bool mono) {
    const QString dot = mono ? QStringLiteral("#f2f2f2")
                             : ThemeManager::instance().color(ThemeKeys::accent).name();
    const QString wire = mono ? QStringLiteral("#8a8a8a")
                              : ThemeManager::instance().color(ThemeKeys::secondaryText).name();
    QString html;
    int i = 0;
    while (i < line.size()) {
        const QChar ch = line.at(i);
        if (ch == QLatin1Char('*')) {
            html += QStringLiteral("<span style='color:%1'>*</span>").arg(dot);
            ++i;
        } else if (ch == QLatin1Char('|') || ch == QLatin1Char('/') || ch == QLatin1Char('\\')) {
            html += QStringLiteral("<span style='color:%1'>%2</span>").arg(wire, QString(ch));
            ++i;
        } else if (ch == QLatin1Char(' ')) {
            html += QLatin1Char(' ');
            ++i;
        } else {
            html += line.mid(i).toHtmlEscaped();
            break;
        }
    }
    return html;
}

void TimelinePanel::refresh() {
    if (m_root.isEmpty()) {
        m_browser->setPlainText(QStringLiteral("No folder open."));
        return;
    }
    QProcess p;
    p.setProcessEnvironment(ChildEnv::sanitized());
    p.setWorkingDirectory(m_root);
    p.start(QStringLiteral("git"),
            {QStringLiteral("log"), QStringLiteral("--graph"),
             QStringLiteral("--pretty=format:%h %ad %s"), QStringLiteral("--date=short"),
             QStringLiteral("-100")});
    p.waitForFinished(10000);
    QStringList rows;
    for (const QString &line :
         QString::fromUtf8(p.readAllStandardOutput()).split(QLatin1Char('\n'))) {
        if (line.trimmed().isEmpty()) continue;
        rows.append(graphLineHtml(line, isMonoTheme()));
    }
    if (rows.isEmpty()) {
        m_browser->setPlainText(QStringLiteral("No history yet."));
        return;
    }
    m_browser->setHtml(QStringLiteral("<pre>") + rows.join(QStringLiteral("\n"))
                       + QStringLiteral("</pre>"));
}

void TimelinePanel::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    refresh();
}

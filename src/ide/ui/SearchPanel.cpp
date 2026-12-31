#include "ide/ui/SearchPanel.h"
#include "ide/core/ChildEnv.h"
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSet>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <algorithm>

SearchPanel::SearchPanel(QWidget *parent) : QWidget(parent) {
    auto *l = new QVBoxLayout(this);
    m_query = new QLineEdit(this);
    m_query->setPlaceholderText(QStringLiteral("Search text… (Enter)"));
    m_replaceEdit = new QLineEdit(this);
    m_replaceEdit->setPlaceholderText(QStringLiteral("Replace with…"));
    auto *row = new QHBoxLayout();
    auto *repBtn = new QPushButton(QStringLiteral("Replace all"), this);
    row->addWidget(m_replaceEdit);
    row->addWidget(repBtn);
    m_results = new QListWidget(this);
    l->addWidget(m_query);
    l->addLayout(row);
    l->addWidget(m_results);
    connect(m_query, &QLineEdit::returnPressed, this, &SearchPanel::runSearch);
    connect(repBtn, &QPushButton::clicked, this, &SearchPanel::runReplace);
    connect(m_results, &QListWidget::itemActivated, this, [this](QListWidgetItem *it) {
        emit openResult(it->data(Qt::UserRole).toString(), it->data(Qt::UserRole + 1).toInt());
    });
}

void SearchPanel::runSearch() {
    m_results->clear();
    const QString q = m_query->text().trimmed();
    if (q.isEmpty() || m_root.isEmpty()) return;
    QProcess p;
    p.setProcessEnvironment(ChildEnv::sanitized());
    QString prog;
    QStringList args;
    const bool hasUpper = std::any_of(q.cbegin(), q.cend(), [](QChar c) { return c.isUpper(); });
    const bool ignoreCase = !m_smartCase || !hasUpper;
    if (!QStandardPaths::findExecutable(QStringLiteral("rg")).isEmpty()) {
        prog = QStringLiteral("rg");
        args << QStringLiteral("--line-number") << QStringLiteral("--no-heading");
        if (!m_useIgnoreFiles) args << QStringLiteral("--no-ignore");
        if (ignoreCase) args << QStringLiteral("--ignore-case");
        args << q << m_root;
    } else {
        prog = QStringLiteral("grep");
        args << QStringLiteral("-rn");
        if (ignoreCase) args << QStringLiteral("-i");
        args << q << m_root;
    }
    p.start(prog, args);
    p.waitForFinished(15000);
    const QString out = QString::fromUtf8(p.readAllStandardOutput());
    for (const QString &line : out.split(QLatin1Char('\n'))) {
        if (line.trimmed().isEmpty()) continue;
        // rg: file:line:col:text ; grep: file:line:text
        const QStringList parts = line.split(QLatin1Char(':'));
        if (parts.size() < 3) continue;
        const QString file = parts[0];
        const int ln = parts[1].toInt();
        auto *it = new QListWidgetItem(line.left(300), m_results);
        it->setData(Qt::UserRole, file);
        it->setData(Qt::UserRole + 1, ln);
        if (m_results->count() > 500) break;
    }
}

QString SearchPanel::replaceInLines(const QString &text, const QList<int> &lines, const QString &query,
                                    const QString &repl) {
    if (query.isEmpty()) return text;
    QSet<int> want(lines.begin(), lines.end());
    QStringList out;
    int n = 0;
    for (const QString &ln : text.split(QLatin1Char('\n'))) {
        ++n;
        QString row = ln;
        if (want.contains(n)) row.replace(query, repl);
        out.append(row);
    }
    return out.join(QLatin1Char('\n'));
}

void SearchPanel::runReplace() {
    const QString q = m_query->text();
    const QString repl = m_replaceEdit->text();
    if (q.isEmpty() || m_results->count() == 0) return;
    if (QMessageBox::question(this, QStringLiteral("Replace"),
                              QStringLiteral("Replace %1 occurrences in %2 files?")
                                  .arg(m_results->count())
                                  .arg([this] {
                                      QSet<QString> f;
                                      for (int i = 0; i < m_results->count(); ++i)
                                          f.insert(m_results->item(i)->data(Qt::UserRole).toString());
                                      return f.size();
                                  }()))
        != QMessageBox::Yes)
        return;
    QMap<QString, QList<int>> byFile;
    for (int i = 0; i < m_results->count(); ++i) {
        QListWidgetItem *it = m_results->item(i);
        byFile[it->data(Qt::UserRole).toString()].append(it->data(Qt::UserRole + 1).toInt());
    }
    for (auto it = byFile.begin(); it != byFile.end(); ++it) {
        QFile f(it.key());
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QString updated = replaceInLines(QString::fromUtf8(f.readAll()), it.value(), q, repl);
        f.close();
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(updated.toUtf8());
    }
    runSearch(); // refresh hits
}

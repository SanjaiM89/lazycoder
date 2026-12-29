#include "ide/languages/IndentationEngine.h"

QString IndentationEngine::indentationForNextLine(const QString &linePrefix,
                                                   const LanguageDefinition *language,
                                                   int fallbackWidth) {
    QString indent;
    for (const QChar ch : linePrefix) {
        if (ch != QLatin1Char(' ') && ch != QLatin1Char('\t')) break;
        indent += ch;
    }
    const QString stripped = linePrefix.trimmed();
    if (stripped.isEmpty()) return indent;

    bool increase = false;
    if (language) {
        for (auto it = language->brackets.cbegin(); it != language->brackets.cend(); ++it) {
            if (stripped.endsWith(it.key())) {
                increase = true;
                break;
            }
        }
        for (const QString &trigger : language->indentAfter) {
            if (!trigger.isEmpty() && stripped.endsWith(trigger)) {
                increase = true;
                break;
            }
        }
    } else {
        increase = stripped.endsWith(QChar(0x7b)) || stripped.endsWith(QLatin1Char('('))
            || stripped.endsWith(QLatin1Char('[')) || stripped.endsWith(QLatin1Char(':'));
    }
    if (!increase) return indent;
    const int width = language ? qBound(1, language->indentWidth, 8) : qBound(1, fallbackWidth, 8);
    indent += language && language->useTabs ? QString(1, QLatin1Char('\t'))
                                            : QString(width, QLatin1Char(' '));
    return indent;
}

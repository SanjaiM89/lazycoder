#pragma once

#include "ide/languages/LanguageRegistry.h"
#include <QString>

// Stateless policy engine; editor widgets only apply the returned indentation.
class IndentationEngine final {
public:
    static QString indentationForNextLine(const QString &linePrefix,
                                          const LanguageDefinition *language,
                                          int fallbackWidth = 4);
};

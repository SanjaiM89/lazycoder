#pragma once

#include "PascalDocument.h"

#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder::pascal {

struct PascalIntentResult {
    bool matched = false;
    QString category;
    QString reason;
    double confidence = 0.0;
    QString suggestedTemplate;
};

struct PascalCatalogItem {
    QString id;
    QString name;
    QString category;
    double width = 1.0;
    double depth = 1.0;
    double height = 1.0;
    QString material = QStringLiteral("oak_wood");
};

PascalIntentResult detectPascalIntent(const QString& prompt);
QVector<PascalCatalogItem> pascalCatalog();
const PascalCatalogItem* pascalCatalogItem(const QString& id);
QStringList pascalCatalogCategories();
QStringList pascalBuildingTemplates();
QString pascalTemplateLabel(const QString& id);

QString generatePlan(PascalDocument* doc, const QString& prompt);
QString applyPromptEdit(PascalDocument* doc, const QString& prompt);
QString applyPromptEditAt(PascalDocument* doc, const QString& prompt, const PascalMarkedSpot& mark);
QStringList pascalMarkSuggestions(const PascalMarkedSpot& mark, const PascalDocument* doc = nullptr);

} // namespace lazycoder::pascal

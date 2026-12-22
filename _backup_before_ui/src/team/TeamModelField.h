#pragma once
#include <QString>
#include <functional>
class QWidget;
namespace lazycoder { class ModelCatalog; }
using lazycoder::ModelCatalog;

struct ModelChoice {
    QString id;      // what the app uses to call the model
    QString label;   // what the user sees
    QString effort;  // e.g. "Max"; empty if the model has none
};

struct ModelField {
    QWidget* widget = nullptr;
    std::function<ModelChoice()> get;
    std::function<void(const ModelChoice&)> set;
};

ModelField makeModelField(QWidget* parent, ModelCatalog* catalog = nullptr,
                             std::function<void()> onPickerOpened = nullptr);
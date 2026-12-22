#include "TeamModelField.h"

#include "ui/composer.h"
#include "ui/mainwindow.h"
#include "ui/modelcatalog.h"
#include "ui/popoverplacement.h"

#include <QObject>
#include <QPushButton>
#include <QStringList>
#include <memory>

namespace {

QString inferProvider(const lazycoder::ModelPickerData &data, const QString &id, const QString &label) {
    const auto contains = [&](const QStringList &list) { return list.contains(id) || list.contains(label); };
    if (contains(data.websiteModels)) return QStringLiteral("website");
    if (contains(data.claudeModels)) return QStringLiteral("claude");
    if (contains(data.detectedModels.value(QStringLiteral("opencode"))))
        return QStringLiteral("opencode");
    if (contains(data.detectedModels.value(QStringLiteral("antigravity"))))
        return QStringLiteral("antigravity");
    if (contains(data.endpointModels)) return QStringLiteral("endpoint");
    return QString();
}

struct FieldState {
    std::shared_ptr<ModelChoice> choice = std::make_shared<ModelChoice>();
    QString provider;
    std::function<void()> refresh;
};

// Role pickers must never fall back to the chat's current model: a new/empty
// role shows no current row, and a saved role highlights exactly its own model.
void applyRoleCurrent(const std::shared_ptr<FieldState> &state, lazycoder::ModelPickerData &data) {
    data.currentOverride = true;
    data.currentProvider = state->provider;
    data.currentModel = state->choice->id;
    data.currentEffort = state->choice->effort.isEmpty() ? QStringLiteral("auto") : state->choice->effort;
    if (data.currentProvider.isEmpty() && !data.currentModel.isEmpty())
        data.currentProvider = inferProvider(data, data.currentModel, state->choice->label);
    if (data.currentProvider.isEmpty() && !data.currentModel.isEmpty())
        data.currentProvider = QStringLiteral("endpoint");
}

lazycoder::ModelPickerOptions teamOptions() {
    lazycoder::ModelPickerOptions options;
    options.compact = true;
    options.shortcuts = false;
    options.autoPosition = false;
    options.wantedHeight = 440;
    options.showComposerFooterText = false;
    options.showReasoningHelp = false;
    options.place = [](QWidget *popup, QWidget *anchor) { lazycoder::placePopup(popup, anchor, 440); };
    return options;
}

} // namespace

ModelField makeModelField(QWidget *parent, ModelCatalog *catalog,
                             std::function<void()> onPickerOpened) {
    auto state = std::make_shared<FieldState>();
    QWidget *window = parent ? parent->window() : nullptr;
    auto *picker = catalog ? lazycoder::createModelPicker(window ? window : parent, catalog, teamOptions())
                          : new lazycoder::ModelPicker(window ? window : parent);
    auto *button = new QPushButton(QStringLiteral("Select model"), parent);
    button->setObjectName(QStringLiteral("modelField"));
    button->setCursor(Qt::PointingHandCursor);
    button->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    state->refresh = [button, state]() {
        if (state->choice->id.isEmpty()) {
            button->setText(QStringLiteral("Select model"));
            return;
        }
        button->setText(state->choice->label +
                        (state->choice->effort.isEmpty() ? QString() : QStringLiteral(" · ") + state->choice->effort));
    };

    // Fresh catalog data each open, with the role's own model as the highlighted
    // row (or no current row for an unsaved role). Chat state is only read,
    // never written.
    if (catalog) {
        picker->setDataSource([catalog, state] {
            lazycoder::ModelPickerData data = catalog->snapshot();
            applyRoleCurrent(state, data);
            return data;
        });
    } else {
        picker->setDataSource([state, window] {
            lazycoder::ModelPickerData data;
            if (auto *main = qobject_cast<lazycoder::MainWindow *>(window)) {
                if (auto *composer = main->modelComposer()) data = composer->pickerData();
            }
            applyRoleCurrent(state, data);
            return data;
        });
    }
    picker->setOptions(teamOptions());
    picker->onPickerOpened = onPickerOpened;

    picker->onModelSelected = [state](const QString &provider, const QString &model) {
        state->provider = provider;
        state->choice->id = model;
        state->choice->label = model;
        state->refresh();
    };
    picker->onReasoningChanged = [state](const QString &level) {
        state->choice->effort = level;
        state->refresh();
    };

    QObject::connect(button, &QPushButton::clicked, parent, [picker, button]() {
        if (picker->isOpen())
            picker->close();
        else
            picker->open(button);
    });

    state->refresh();

    ModelField field;
    field.widget = button;
    field.get = [state]() { return *state->choice; };
    field.set = [state, catalog, window](const ModelChoice &choice) {
        state->choice = std::make_shared<ModelChoice>(choice);
        if (catalog) {
            state->provider = inferProvider(catalog->snapshot(), choice.id, choice.label);
        } else if (auto *main = qobject_cast<lazycoder::MainWindow *>(window)) {
            if (auto *composer = main->modelComposer())
                state->provider = inferProvider(composer->pickerData(), choice.id, choice.label);
        } else {
            state->provider.clear();
        }
        state->refresh();
    };
    return field;
}
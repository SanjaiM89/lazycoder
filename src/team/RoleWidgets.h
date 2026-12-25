#pragma once
#include <QAbstractButton>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <functional>
#include "TeamModelField.h"
#include "core/theme.h"
#include "ui/glass_surfaces.h"
#include "TeamRoles.h"

namespace lazycoder { class ModelCatalog; }
using lazycoder::ModelCatalog;

class RoleCard : public QAbstractButton {
public:
    RoleCard(const Role& role, bool isAddTile, QWidget* parent = nullptr)
        : QAbstractButton(parent), role_(role), add_(isAddTile) {
        setAttribute(Qt::WA_Hover);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    QSize sizeHint() const override {
        return QSize(200, fontMetrics().height() * 3 + 44);
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool active = underMouse() || hasFocus();
        const bool glass = lazycoder::backdrop::active();
        const lazycoder::Theme& th = lazycoder::ThemeManager::instance().theme();
        const QColor ac = glass ? lazycoder::backdrop::accent() : QColor("#7c8cff");
        const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPen pen(active ? ac : (glass ? th.borderTertiary : QColor("#2e2e2e")), 1);
        if (add_) pen.setStyle(Qt::DashLine);
        if (glass) {
            lazycoder::backdrop::surface(this, p, bounds, 12, lazycoder::backdrop::Level::Card);
        } else {
            p.setPen(pen);
            p.setBrush(QColor(active ? "#282828" : (add_ ? "#1c1c1c" : "#222222")));
            p.drawRoundedRect(bounds, 12, 12);
        }
        if (active && glass) {
            p.setPen(QPen(pen));
            p.setBrush(th.alpha(ac, 0.10));
            p.drawRoundedRect(bounds, 12, 12);
        }
        const QColor textPrimary = glass ? th.textPrimary : QColor("#ececec");
        const QColor textMuted = glass ? th.textMuted : QColor("#8a8a8a");

        if (add_) {
            p.setPen(textPrimary);
            p.drawText(rect(), Qt::AlignCenter, QStringLiteral("+  Add role"));
            return;
        }

        const int pad = 14, lh = fontMetrics().height();
        const int w = width() - pad * 2;
        int y = 14;

        QFont bold = font();
        bold.setWeight(QFont::DemiBold);
        p.setFont(bold);
        p.setPen(textPrimary);
        p.drawText(QRect(pad, y, w, lh), Qt::AlignVCenter,
                   QFontMetrics(bold).elidedText(role_.name, Qt::ElideRight, w));
        y += lh + 8;

        p.setFont(font());
        QString model = role_.modelId.isEmpty() ? QStringLiteral("Select model") : role_.modelLabel;
        if (!role_.modelId.isEmpty() && !role_.effort.isEmpty()) model += QStringLiteral(" - ") + role_.effort;
        p.setPen(role_.modelId.isEmpty() ? (glass ? th.warning : QColor("#fbbf24")) : textPrimary);
        p.drawText(QRect(pad, y, w, lh), Qt::AlignVCenter,
                   fontMetrics().elidedText(model, Qt::ElideRight, w));
        y += lh + 8;

        p.setPen(textMuted);
        p.drawText(QRect(pad, y, w, lh), Qt::AlignVCenter,
                   fontMetrics().elidedText(roleKindName(role_.kind) + QStringLiteral("  |  ") + role_.prompt.simplified(),
                                            Qt::ElideRight, w));
    }

private:
    Role role_;
    bool add_;
};

class RoleEditorPage : public QWidget {
public:
    std::function<void(const Role&)> onSave;
    std::function<void(const QString&)> onDelete;
    std::function<void()> onCancel;

    ModelCatalog* catalog_ = nullptr;

    explicit RoleEditorPage(QWidget* parent = nullptr, ModelCatalog* catalog = nullptr,
                          std::function<void()> onPickerOpened = nullptr)
        : QWidget(parent), catalog_(catalog) {
        auto* inner = new QWidget;
        inner->setMaximumWidth(760);
        auto* v = new QVBoxLayout(inner);
        v->setSpacing(8);

        title_ = new QLabel;
        title_->setObjectName("h1");
        name_ = new QLineEdit;
        name_->setPlaceholderText(QStringLiteral("e.g. Frontend engineer, QA, Security reviewer"));
        kind_ = new QComboBox;
        for (int i = 0; i < 3; ++i) kind_->addItem(roleKindName(static_cast<RoleKind>(i)));
        model_ = makeModelField(inner, catalog_, onPickerOpened);
        prompt_ = new QPlainTextEdit;
        prompt_->setObjectName(QStringLiteral("rolePrompt"));
        prompt_->setPlaceholderText(QStringLiteral("Instructions for this role..."));
        prompt_->setMinimumHeight(220);
        error_ = new QLabel;
        error_->setObjectName("error");

        v->addWidget(title_);
        v->addSpacing(8);
        v->addWidget(new QLabel(QStringLiteral("Name")));
        v->addWidget(name_);
        v->addWidget(new QLabel(QStringLiteral("Type")));
        v->addWidget(kind_);
        v->addWidget(new QLabel(QStringLiteral("Model")));
        v->addWidget(model_.widget, 0, Qt::AlignLeft);
        v->addWidget(new QLabel(QStringLiteral("Prompt")));
        v->addWidget(prompt_, 1);
        v->addWidget(error_);

        delete_ = new QPushButton(QStringLiteral("Delete role"));
        auto* cancel = new QPushButton(QStringLiteral("Cancel"));
        auto* save = new QPushButton(QStringLiteral("Save"));
        save->setObjectName("primary");
        auto* row = new QHBoxLayout;
        row->addWidget(delete_);
        row->addStretch();
        row->addWidget(cancel);
        row->addWidget(save);
        v->addLayout(row);

        auto* h = new QHBoxLayout(this);
        h->addStretch(1);
        h->addWidget(inner, 8);
        h->addStretch(1);

        QObject::connect(cancel, &QPushButton::clicked, this, [this] { if (onCancel) onCancel(); });
        QObject::connect(save, &QPushButton::clicked, this, [this] { submit(); });
        QObject::connect(delete_, &QPushButton::clicked, this, [this] {
            if (!confirmDelete_) {
                confirmDelete_ = true;
                delete_->setText(QStringLiteral("Click again to delete"));
                return;
            }
            if (onDelete) onDelete(role_.id);
        });
    }

    void edit(const Role& role, bool isNew) {
        role_ = role;
        confirmDelete_ = false;
        title_->setText(isNew ? QStringLiteral("New role") : QStringLiteral("Edit role"));
        name_->setText(role.name);
        kind_->setCurrentIndex(static_cast<int>(role.kind));
        model_.set(ModelChoice{role.modelId, role.modelLabel, role.effort});
        prompt_->setPlainText(role.prompt);
        delete_->setText(QStringLiteral("Delete role"));
        delete_->setVisible(!isNew);
        error_->clear();
    }

private:
    void submit() {
        const ModelChoice m = model_.get();
        if (name_->text().trimmed().isEmpty()) { error_->setText(QStringLiteral("Enter a name.")); return; }
        if (m.id.isEmpty()) { error_->setText(QStringLiteral("Select a model.")); return; }
        if (prompt_->toPlainText().trimmed().isEmpty()) { error_->setText(QStringLiteral("Enter a prompt.")); return; }
        role_.name = name_->text().trimmed();
        role_.kind = static_cast<RoleKind>(kind_->currentIndex());
        role_.modelId = m.id;
        role_.modelLabel = m.label;
        role_.effort = m.effort;
        role_.prompt = prompt_->toPlainText().trimmed();
        if (onSave) onSave(role_);
    }

    Role role_;
    ModelField model_;
    QLabel* title_ = nullptr;
    QLabel* error_ = nullptr;
    QLineEdit* name_ = nullptr;
    QComboBox* kind_ = nullptr;
    QPlainTextEdit* prompt_ = nullptr;
    QPushButton* delete_ = nullptr;
    bool confirmDelete_ = false;
};
#pragma once
#include <functional>
#include <QVector>
#include <QWidget>
#include "TeamWidgets.h"
#include "RoleWidgets.h"

class QFrame;
class QGridLayout;
class QLabel;
namespace lazycoder { class ModelCatalog; }
using lazycoder::ModelCatalog;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;

class TeamPage : public QWidget {
public:
    explicit TeamPage(QWidget* parent = nullptr, ModelCatalog* catalog = nullptr,
                      std::function<void()> pickerOpened = nullptr);

    std::function<void()> onPickerOpened;

private:
    enum class Stage { Planned, NeedsAnswer, Running };

    QWidget* buildSetup();
    QWidget* buildBoard();
    void loadSampleTickets();
    void approve();
    void refresh();
    void showDetail(int index);
    void rebuildRoles();
    void openEditor(const Role& role, bool isNew);

    QStackedWidget* stack_ = nullptr;
    QVBoxLayout* columns_[4] = {};
    QLabel* columnTitles_[4] = {};
    QLabel* progress_ = nullptr;
    QLabel* bannerText_ = nullptr;
    QLabel* detailTitle_ = nullptr;
    QLabel* detailMeta_ = nullptr;
    QLabel* detailActivity_ = nullptr;
    QPlainTextEdit* detailDiff_ = nullptr;
    QFrame* banner_ = nullptr;
    QFrame* detail_ = nullptr;
    QPushButton* bannerMain_ = nullptr;
    QPushButton* bannerAlt_ = nullptr;

    QVector<Ticket> tickets_;
    Stage stage_ = Stage::Planned;
    int selected_ = -1;

    QVector<Role> roles_;
    QGridLayout* roleGrid_ = nullptr;
    QLabel* setupError_ = nullptr;
    RoleEditorPage* editor_ = nullptr;
    ModelCatalog* catalog_ = nullptr;
    QString seniorOwner_;
};
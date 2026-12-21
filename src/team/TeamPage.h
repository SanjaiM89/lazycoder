#pragma once
#include <QVector>
#include <QWidget>
#include "TeamWidgets.h"

class QFrame;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;

class TeamPage : public QWidget {
public:
    explicit TeamPage(QWidget* parent = nullptr);

private:
    enum class Stage { Planned, NeedsAnswer, Running };

    QWidget* buildSetup();
    QWidget* buildBoard();
    void loadSampleTickets();
    void approve();
    void refresh();
    void showDetail(int index);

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
};
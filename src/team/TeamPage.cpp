#include "TeamPage.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace {

QLabel* makeLabel(const QString& text, const QString& name = QString()) {
    auto* l = new QLabel(text);
    l->setObjectName(name);
    l->setWordWrap(true);
    return l;
}

QPushButton* makeButton(const QString& text, bool primary = false) {
    auto* b = new QPushButton(text);
    if (primary) b->setObjectName("primary");
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

QFrame* makeRoleCard(const QString& role, const QString& model, const QString& job) {
    auto* card = new QFrame;
    card->setObjectName("panel");
    auto* v = new QVBoxLayout(card);
    v->setContentsMargins(14, 12, 14, 12);
    v->setSpacing(4);
    v->addWidget(makeLabel(role, QStringLiteral("strong")));
    v->addWidget(makeLabel(model));
    v->addWidget(makeLabel(job, QStringLiteral("muted")));
    v->addStretch();
    return card;
}

const char* kStyle = R"(
#teamPage { background: #181818; }
#teamPage QLabel { color: #ececec; background: transparent; }
#teamPage QLabel#muted { color: #8a8a8a; }
#teamPage QLabel#strong { font-weight: 600; }
#teamPage QLabel#h1 { font-size: 26px; font-weight: 600; }
#teamPage QFrame#panel { background: #222222; border: 1px solid #2e2e2e; border-radius: 12px; }
#teamPage QFrame#banner { background: #2a2314; border: 1px solid #5c4a16; border-radius: 10px; }
#teamPage QPlainTextEdit { background: #222222; color: #ececec; border: 1px solid #2e2e2e; border-radius: 12px; padding: 10px; }
#teamPage QPlainTextEdit:focus { border-color: #7c8cff; }
#teamPage QPushButton { background: #262626; color: #ececec; border: 1px solid #353535; border-radius: 8px; padding: 7px 14px; }
#teamPage QPushButton:hover { background: #303030; }
#teamPage QPushButton#primary { background: #ececec; color: #181818; border: none; font-weight: 600; }
#teamPage QPushButton#primary:hover { background: #ffffff; }
#teamPage QScrollArea, #teamPage QScrollArea > QWidget > QWidget { background: transparent; border: none; }
)";

} // namespace

TeamPage::TeamPage(QWidget* parent) : QWidget(parent) {
    setObjectName("teamPage");
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(QString::fromUtf8(kStyle));

    stack_ = new QStackedWidget;
    stack_->addWidget(buildSetup());
    stack_->addWidget(buildBoard());

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(24, 20, 24, 20);
    root->addWidget(stack_);
}

QWidget* TeamPage::buildSetup() {
    auto* page = new QWidget;
    auto* inner = new QWidget;
    inner->setMaximumWidth(760);

    auto* v = new QVBoxLayout(inner);
    v->setSpacing(14);
    v->addStretch();

    auto* heading = makeLabel(QStringLiteral("What should your team build?"), QStringLiteral("h1"));
    heading->setAlignment(Qt::AlignHCenter);
    v->addWidget(heading);

    auto* input = new QPlainTextEdit;
    input->setPlaceholderText(QStringLiteral("Describe the whole project..."));
    input->setFixedHeight(120);
    v->addWidget(input);

    auto* roles = new QHBoxLayout;
    roles->setSpacing(10);
    roles->addWidget(makeRoleCard(QStringLiteral("Tech lead"), QStringLiteral("Claude Opus 5.5"), QStringLiteral("Plans and does final check")), 1);
    roles->addWidget(makeRoleCard(QStringLiteral("Senior"), QStringLiteral("Claude Sonnet 5.5"), QStringLiteral("Reviews and unblocks")), 1);
    roles->addWidget(makeRoleCard(QStringLiteral("Juniors x 2"), QStringLiteral("Solar Mini 4.5"), QStringLiteral("Build small tickets")), 1);
    v->addLayout(roles);

    auto* make = makeButton(QStringLiteral("Make plan"), true);
    v->addWidget(make, 0, Qt::AlignRight);
    v->addStretch();

    QObject::connect(make, &QPushButton::clicked, this, [this, input] {
        if (input->toPlainText().trimmed().isEmpty()) {
            input->setFocus();
            return;
        }
        loadSampleTickets();
        stage_ = Stage::Planned;
        selected_ = -1;
        detail_->hide();
        refresh();
        stack_->setCurrentIndex(1);
    });

    auto* h = new QHBoxLayout(page);
    h->addStretch(1);
    h->addWidget(inner, 8);
    h->addStretch(1);
    return page;
}

QWidget* TeamPage::buildBoard() {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(12);

    auto* header = new QHBoxLayout;
    header->addWidget(makeLabel(QStringLiteral("Team board"), QStringLiteral("h1")));
    header->addStretch();
    progress_ = new QLabel;
    progress_->setObjectName(QStringLiteral("muted"));
    header->addWidget(progress_);
    auto* pause = makeButton(QStringLiteral("Pause all"));
    auto* back = makeButton(QStringLiteral("New project"));
    header->addWidget(pause);
    header->addWidget(back);
    v->addLayout(header);

    QObject::connect(pause, &QPushButton::clicked, this, [pause] {
        pause->setText(pause->text() == QStringLiteral("Pause all") ? QStringLiteral("Resume all") : QStringLiteral("Pause all"));
    });
    QObject::connect(back, &QPushButton::clicked, this, [this] {
        stack_->setCurrentIndex(0);
    });

    banner_ = new QFrame;
    banner_->setObjectName("banner");
    auto* bh = new QHBoxLayout(banner_);
    bannerText_ = makeLabel(QString());
    bannerAlt_ = makeButton(QString());
    bannerMain_ = makeButton(QString(), true);
    bh->addWidget(bannerText_, 1);
    bh->addWidget(bannerAlt_);
    bh->addWidget(bannerMain_);
    v->addWidget(banner_);

    QObject::connect(bannerMain_, &QPushButton::clicked, this, [this] {
        if (stage_ == Stage::Planned) approve();
        else { stage_ = Stage::Running; refresh(); }
    });
    QObject::connect(bannerAlt_, &QPushButton::clicked, this, [this] {
        if (stage_ == Stage::Planned) stack_->setCurrentIndex(0);
        else { stage_ = Stage::Running; refresh(); }
    });

    auto* body = new QHBoxLayout;
    body->setSpacing(12);
    for (int i = 0; i < 4; ++i) {
        auto* col = new QVBoxLayout;
        columnTitles_[i] = new QLabel;
        columnTitles_[i]->setObjectName(QStringLiteral("muted"));
        col->addWidget(columnTitles_[i]);

        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* list = new QWidget;
        columns_[i] = new QVBoxLayout(list);
        columns_[i]->setContentsMargins(0, 0, 0, 0);
        columns_[i]->setSpacing(8);
        scroll->setWidget(list);
        col->addWidget(scroll);
        body->addLayout(col, 1);
    }

    detail_ = new QFrame;
    detail_->setObjectName("panel");
    detail_->setFixedWidth(300);
    auto* d = new QVBoxLayout(detail_);
    d->setContentsMargins(14, 14, 14, 14);
    d->setSpacing(10);
    detailTitle_ = makeLabel(QString(), QStringLiteral("strong"));
    detailMeta_ = makeLabel(QString(), QStringLiteral("muted"));
    detailActivity_ = makeLabel(QString());
    detailDiff_ = new QPlainTextEdit;
    detailDiff_->setReadOnly(true);
    auto* escalate = makeButton(QStringLiteral("Send to senior"));
    auto* close = makeButton(QStringLiteral("Close"));
    d->addWidget(detailTitle_);
    d->addWidget(detailMeta_);
    d->addWidget(detailActivity_);
    d->addWidget(detailDiff_, 1);
    d->addWidget(escalate);
    d->addWidget(close);
    detail_->hide();
    body->addWidget(detail_);
    v->addLayout(body, 1);

    QObject::connect(close, &QPushButton::clicked, this, [this] { detail_->hide(); });
    QObject::connect(escalate, &QPushButton::clicked, this, [this] {
        if (selected_ < 0 || selected_ >= tickets_.size()) return;
        tickets_[selected_].owner = QStringLiteral("Senior - Claude Sonnet 5.5");
        refresh();
        showDetail(selected_);
    });
    return page;
}

void TeamPage::loadSampleTickets() {
    tickets_ = {
        {QStringLiteral("T1"), QStringLiteral("Create user model"), QStringLiteral("Junior A - Solar Mini 4.5"), QStringLiteral("Waiting to start"), QStringLiteral("No changes yet"), TicketStatus::Waiting},
        {QStringLiteral("T2"), QStringLiteral("Add login endpoint"), QStringLiteral("Junior B - Solar Mini 4.5"), QStringLiteral("Waiting for T1"), QStringLiteral("No changes yet"), TicketStatus::Waiting},
        {QStringLiteral("T3"), QStringLiteral("Session security"), QStringLiteral("Senior - Claude Sonnet 5.5"), QStringLiteral("Waiting for T2"), QStringLiteral("No changes yet"), TicketStatus::Waiting},
        {QStringLiteral("T4"), QStringLiteral("Write login tests"), QStringLiteral("Junior A - Solar Mini 4.5"), QStringLiteral("Waiting for T3"), QStringLiteral("No changes yet"), TicketStatus::Waiting},
    };
}

void TeamPage::approve() {
    tickets_[0].status = TicketStatus::Done;
    tickets_[0].activity = QStringLiteral("Tests passed. Approved by senior.");
    tickets_[0].diff = QStringLiteral("+ class User:\n+     email: str\n+     password_hash: str");
    tickets_[1].status = TicketStatus::Working;
    tickets_[1].activity = QStringLiteral("Edited auth.py, 1 test failed, retrying (try 2 of 2)");
    tickets_[1].diff = QStringLiteral("- return user\n+ return create_session(user)");
    tickets_[2].status = TicketStatus::Review;
    tickets_[2].activity = QStringLiteral("Senior is reviewing");
    stage_ = Stage::NeedsAnswer;
    refresh();
}

void TeamPage::refresh() {
    static const QString names[4] = {QStringLiteral("Waiting"), QStringLiteral("Working"),
                                     QStringLiteral("Review"), QStringLiteral("Done")};
    int counts[4] = {0, 0, 0, 0};

    for (auto* column : columns_) {
        while (QLayoutItem* item = column->takeAt(0)) {
            if (QWidget* w = item->widget()) {
                w->hide();
                w->deleteLater();
            }
            delete item;
        }
    }

    for (int i = 0; i < tickets_.size(); ++i) {
        const int c = static_cast<int>(tickets_[i].status);
        ++counts[c];
        auto* card = new TicketCard(tickets_[i]);
        card->onClick = [this, i] { showDetail(i); };
        columns_[c]->addWidget(card);
    }

    for (int c = 0; c < 4; ++c) {
        columns_[c]->addStretch();
        columnTitles_[c]->setText(QStringLiteral("%1  %2").arg(names[c]).arg(counts[c]));
    }

    progress_->setText(QStringLiteral("%1 of %2 done").arg(counts[3]).arg(tickets_.size()));

    banner_->setVisible(stage_ != Stage::Running);
    if (stage_ == Stage::Planned) {
        bannerText_->setText(QStringLiteral("Plan ready. Check the tickets, then approve."));
        bannerAlt_->setText(QStringLiteral("Edit project"));
        bannerMain_->setText(QStringLiteral("Approve and start"));
    } else if (stage_ == Stage::NeedsAnswer) {
        bannerText_->setText(QStringLiteral("Needs you: when should a login session expire?"));
        bannerAlt_->setText(QStringLiteral("1 day"));
        bannerMain_->setText(QStringLiteral("30 days"));
    }
}

void TeamPage::showDetail(int index) {
    if (index < 0 || index >= tickets_.size()) return;
    selected_ = index;
    const Ticket& t = tickets_[index];
    detailTitle_->setText(t.id + QStringLiteral("  ") + t.title);
    detailMeta_->setText(t.owner);
    detailActivity_->setText(t.activity);
    detailDiff_->setPlainText(t.diff);
    detail_->show();
}
#include "TeamPage.h"
#include "TeamChatWorkspace.h"
#include "TeamNetworkView.h"
#include "TeamRunner.h"
#include "team/Memory.h"

#include <algorithm>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFileDialog>
#include <QGridLayout>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QPointer>
#include <QPropertyAnimation>
#include <QTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QDesktopServices>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QUrl>

#include "agent/agentloop.h"
#include "core/conversationstore.h"
#include "core/modelpresets.h"
#include "core/theme.h"
#include "core/tokens.h"
#include "ui/composer.h"
#include "ui/glass_surfaces.h"
#include "ui/modelcatalog.h"
#include "ui/modelpickerdata.h"
#include "ui/threadview.h"
#include "ui/widgets.h"

using lazycoder::AgentLoop;
using lazycoder::Composer;
using lazycoder::Message;
using lazycoder::Session;
using lazycoder::ThreadView;
using lazycoder::ToolCall;
#include <QStackedWidget>
#include <QStringList>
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

const char* kStyle = R"(
#teamPage { background: #181818; }
#teamPage QLabel { color: #ececec; background: transparent; }
#teamPage QLabel#muted { color: #8a8a8a; }
#teamPage QLabel#strong { font-weight: 600; }
#teamPage QLabel#h1 { font-size: 26px; font-weight: 600; }
#teamPage QFrame#panel { background: #222222; border: 1px solid #2e2e2e; border-radius: 12px; }
#teamPage QFrame#banner { background: #2a2314; border: 1px solid #5c4a16; border-radius: 10px; }
#teamPage QPlainTextEdit#diff, #teamPage QPlainTextEdit#rolePrompt { background: #222222; color: #ececec; border: 1px solid #2e2e2e; border-radius: 12px; padding: 10px; }
#teamPage QPlainTextEdit#diff:focus, #teamPage QPlainTextEdit#rolePrompt:focus { border-color: #7c8cff; }
#teamPage QPushButton { background: #262626; color: #ececec; border: 1px solid #353535; border-radius: 8px; padding: 7px 14px; }
#teamPage QPushButton:hover { background: #303030; }
#teamPage QPushButton#primary { background: #ececec; color: #181818; border: none; font-weight: 600; }
#teamPage QPushButton#primary:hover { background: #ffffff; }
#teamPage QPushButton#roleChip { text-align: left; padding: 7px 10px; font-size: 11px; }
#teamPage QLabel#teamFolder { color: #8a8a8a; font-size: 12px; }
#teamPage QLabel#teamState { background: #2a2440; color: #b7a6ff; border-radius: 8px; padding: 3px 8px; font-weight: 600; }
#teamPage QLabel#teamProgress { color: #8a8a8a; }
#teamPage QLabel#teamGoal { color: #b8b8b8; }
#teamPage QLabel#emptyLine { font-size: 15px; color: #b8b8b8; }
#teamPage QLabel#detailTitle { font-weight: 600; font-size: 14px; }
#teamPage QLabel#detailMeta, #teamPage QLabel#detailActivity, #teamPage QLabel#detailGoal,
#teamPage QLabel#detailCheck, #teamPage QLabel#detailFeedback { color: #b8b8b8; font-size: 12px; }
#teamPage QPlainTextEdit#activityFeed { background: #1c1c1c; color: #b8b8b8; border: 1px solid #2e2e2e; border-radius: 8px; padding: 6px; font-size: 11px; }
#teamPage QScrollArea, #teamPage QScrollArea > QWidget > QWidget { background: transparent; border: none; }
#teamPage QLineEdit, #teamPage QComboBox { background: #222222; color: #ececec; border: 1px solid #2e2e2e; border-radius: 8px; padding: 8px 10px; }
#teamPage QLineEdit:focus, #teamPage QComboBox:focus { border-color: #7c8cff; }
#teamPage QComboBox QAbstractItemView { background: #222222; color: #ececec; selection-background-color: #333333; }
#teamPage QLabel#error { color: #f87171; }
#teamPage QPushButton#modelField { text-align: left; }
#teamPage QLabel#teamIteration { color: #b7a6ff; font-size: 12px; }
#teamPage QLabel#teamSpend { color: #b8b8b8; font-size: 12px; }
#teamPage QLabel#columnWaiting, #teamPage QLabel#columnWorking,
#teamPage QLabel#columnReview, #teamPage QLabel#columnDone { color: #8a8a8a; }
)";

QString teamStyle()
{
    const lazycoder::Theme& th = lazycoder::ThemeManager::instance().theme();
    if (!lazycoder::backdrop::active()) {
        // Use active theme tokens for both charcoal-dark and charcoal-light.
        // Do not style generic `#teamPage QLabel` because that cascades into
        // the embedded ThreadView's message bubbles, error cards and footers.
        auto css = [](const QColor& c) {
            if (c.alpha() == 255) return c.name(QColor::HexRgb);
            return QStringLiteral("rgba(%1,%2,%3,%4)")
                .arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
        };
        const QString bgLayout = css(th.bgLayout);
        const QString bgContainer = css(th.bgContainer);
        const QString bgSubtle = css(th.bgSubtle);
        const QString bgHover = css(th.bgHover);
        const QString border = css(th.border);
        const QString borderStrong = css(th.borderStrong);
        const QString textPrimary = css(th.textPrimary);
        const QString textSecondary = css(th.textSecondary);
        const QString textMuted = css(th.textMuted);
        const QString violet = css(th.violet);
        const QString violetSoft = css(th.violetSoft);
        const QString violetFg = css(th.violetFg);
        const QString primaryHover = css(th.violetHover);
        const QString warningSoft = css(th.warningSoft);
        const QString warningBorder = css(th.alpha(th.warning, 0.45));
        const QString danger = css(th.danger);
        return QStringLiteral(R"(
#teamPage { background: %1; }
#teamPage QLabel#muted { color: %9; background: transparent; }
#teamPage QLabel#strong { font-weight: 600; color: %7; background: transparent; }
#teamPage QLabel#h1, #teamPage QLabel#roleChatTitle { font-size: 26px; font-weight: 600; color: %7; background: transparent; }
#teamPage QFrame#panel { background: %2; border: 1px solid %5; border-radius: 12px; }
#teamPage QFrame#banner { background: %14; border: 1px solid %15; border-radius: 10px; }
#teamPage QPlainTextEdit#diff, #teamPage QPlainTextEdit#rolePrompt { background: %2; color: %7; border: 1px solid %5; border-radius: 12px; padding: 10px; }
#teamPage QPlainTextEdit#diff:focus, #teamPage QPlainTextEdit#rolePrompt:focus { border-color: %10; }
#teamPage QPushButton { background: %2; color: %7; border: 1px solid %6; border-radius: 8px; padding: 7px 14px; }
#teamPage QPushButton:hover { background: %4; }
#teamPage QPushButton#primary { background: %10; color: %12; border: none; font-weight: 600; }
#teamPage QPushButton#primary:hover { background: %13; }
#teamPage QPushButton#roleChip { text-align: left; padding: 7px 10px; font-size: 11px; }
#teamPage QLabel#teamFolder { color: %9; font-size: 12px; background: transparent; }
#teamPage QLabel#teamState { background: %11; color: %10; border-radius: 8px; padding: 3px 8px; font-weight: 600; }
#teamPage QLabel#teamProgress { color: %9; background: transparent; }
#teamPage QLabel#teamGoal { color: %8; background: transparent; }
#teamPage QLabel#emptyLine { font-size: 15px; color: %8; background: transparent; }
#teamPage QLabel#detailTitle { font-weight: 600; font-size: 14px; color: %7; background: transparent; }
#teamPage QLabel#detailMeta, #teamPage QLabel#detailActivity, #teamPage QLabel#detailGoal,
#teamPage QLabel#detailCheck, #teamPage QLabel#detailFeedback { color: %8; font-size: 12px; background: transparent; }
#teamPage QPlainTextEdit#activityFeed { background: %3; color: %8; border: 1px solid %5; border-radius: 8px; padding: 6px; font-size: 11px; }
#teamPage QScrollArea, #teamPage QScrollArea > QWidget > QWidget { background: transparent; border: none; }
#teamPage QLineEdit, #teamPage QComboBox { background: %2; color: %7; border: 1px solid %5; border-radius: 8px; padding: 8px 10px; }
#teamPage QLineEdit:focus, #teamPage QComboBox:focus { border-color: %10; }
#teamPage QComboBox QAbstractItemView { background: %2; color: %7; selection-background-color: %11; selection-color: %7; }
#teamPage QLabel#error { color: %16; background: transparent; }
#teamPage QPushButton#modelField { text-align: left; }
#teamPage QLabel#teamIteration { color: %10; font-size: 12px; background: transparent; }
#teamPage QLabel#teamSpend { color: %8; font-size: 12px; background: transparent; }
#teamPage QLabel#columnWaiting, #teamPage QLabel#columnWorking,
#teamPage QLabel#columnReview, #teamPage QLabel#columnDone { color: %8; background: transparent; }
)")
            .arg(bgLayout, bgContainer, bgSubtle, bgHover, border, borderStrong,
                 textPrimary, textSecondary, textMuted)
            .arg(violet, violetSoft, violetFg, primaryHover, warningSoft, warningBorder, danger);
    }
    const QColor accent = lazycoder::backdrop::accent();
    const QString textPrimary = QStringLiteral("rgba(255,255,255,235)");
    const QString textSecondary = QStringLiteral("rgba(255,255,255,166)");
    const QString textMuted = QStringLiteral("rgba(255,255,255,115)");
    QString q = QString::fromUtf8(kStyle);
    const QString glass = QStringLiteral("rgba(255,255,255,%1)");
    q.replace(QStringLiteral("#teamPage { background: #181818; }"),
              QStringLiteral("#teamPage { background: transparent; }"));
    q.replace(QStringLiteral("#teamPage QLabel { color: #ececec; background: transparent; }"),
              QString());
    q.replace(QStringLiteral("#teamPage QLabel#muted { color: #8a8a8a; }"),
              QStringLiteral("#teamPage QLabel#muted { color: %1; }").arg(textMuted));
    q.replace(QStringLiteral("#teamPage QFrame#panel { background: #222222; border: 1px solid #2e2e2e; border-radius: 12px; }"),
              QStringLiteral("#teamPage QFrame#panel { background: %1; border: none; border-radius: 8px; }")
                  .arg(glass.arg(14)));
    q.replace(QStringLiteral("#teamPage QFrame#banner { background: #2a2314; border: 1px solid #5c4a16; border-radius: 10px; }"),
              QStringLiteral("#teamPage QFrame#banner { background: rgba(%1,%2,%3,34); border: none; border-radius: 8px; }")
                  .arg(accent.red()).arg(accent.green()).arg(accent.blue()));
    q.replace(QStringLiteral("#teamPage QPlainTextEdit#diff, #teamPage QPlainTextEdit#rolePrompt { background: #222222; color: #ececec; border: 1px solid #2e2e2e; border-radius: 12px; padding: 10px; }"),
              QStringLiteral("#teamPage QPlainTextEdit#diff, #teamPage QPlainTextEdit#rolePrompt { background: %1; color: %2; border: none; border-radius: 8px; padding: 10px; }")
                  .arg(glass.arg(14), textPrimary));
    q.replace(QStringLiteral("#teamPage QPlainTextEdit#diff:focus, #teamPage QPlainTextEdit#rolePrompt:focus { border-color: #7c8cff; }"),
              QStringLiteral("#teamPage QPlainTextEdit#diff:focus, #teamPage QPlainTextEdit#rolePrompt:focus { border: 1px solid %1; }").arg(accent.name()));
    q.replace(QStringLiteral("#teamPage QPushButton { background: #262626; color: #ececec; border: 1px solid #353535; border-radius: 8px; padding: 7px 14px; }"),
              QStringLiteral("#teamPage QPushButton { background: %1; color: %2; border: none; border-radius: 8px; padding: 7px 14px; }")
                  .arg(glass.arg(14), textPrimary));
    q.replace(QStringLiteral("#teamPage QPushButton:hover { background: #303030; }"),
              QStringLiteral("#teamPage QPushButton:hover { background: %1; }").arg(glass.arg(22)));
    q.replace(QStringLiteral("#teamPage QPushButton#primary { background: #ececec; color: #181818; border: none; font-weight: 600; }"),
              QStringLiteral("#teamPage QPushButton#primary { background: %1; color: %2; border: none; font-weight: 600; }")
                  .arg(accent.name(), th.primaryFg.name()));
    q.replace(QStringLiteral("#teamPage QPushButton#primary:hover { background: #ffffff; }"),
              QStringLiteral("#teamPage QPushButton#primary:hover { background: %1; }").arg(accent.lighter(115).name()));
    q.replace(QStringLiteral("#teamPage QLabel#teamFolder { color: #8a8a8a; font-size: 12px; }"),
              QStringLiteral("#teamPage QLabel#teamFolder { color: %1; font-size: 12px; }").arg(textMuted));
    q.replace(QStringLiteral("#teamPage QLabel#teamState { background: #2a2440; color: #b7a6ff; border-radius: 8px; padding: 3px 8px; font-weight: 600; }"),
              QStringLiteral("#teamPage QLabel#teamState { background: %1; color: %2; border-radius: 8px; padding: 3px 8px; font-weight: 600; }")
                  .arg(glass.arg(22), accent.name()));
    q.replace(QStringLiteral("#teamPage QLabel#teamProgress { color: #8a8a8a; }"),
              QStringLiteral("#teamPage QLabel#teamProgress { color: %1; }").arg(textMuted));
    q.replace(QStringLiteral("#teamPage QLabel#teamGoal { color: #b8b8b8; }"),
              QStringLiteral("#teamPage QLabel#teamGoal { color: %1; }").arg(textSecondary));
    q.replace(QStringLiteral("#teamPage QLabel#emptyLine { font-size: 15px; color: #b8b8b8; }"),
              QStringLiteral("#teamPage QLabel#emptyLine { font-size: 15px; color: %1; }").arg(textSecondary));
    q.replace(QStringLiteral("#teamPage QLabel#detailMeta, #teamPage QLabel#detailActivity, #teamPage QLabel#detailGoal,\n#teamPage QLabel#detailCheck, #teamPage QLabel#detailFeedback { color: #b8b8b8; font-size: 12px; }"),
              QStringLiteral("#teamPage QLabel#detailMeta, #teamPage QLabel#detailActivity, #teamPage QLabel#detailGoal,\n#teamPage QLabel#detailCheck, #teamPage QLabel#detailFeedback { color: %1; font-size: 12px; }").arg(textSecondary));
    q.replace(QStringLiteral("#teamPage QPlainTextEdit#activityFeed { background: #1c1c1c; color: #b8b8b8; border: 1px solid #2e2e2e; border-radius: 8px; padding: 6px; font-size: 11px; }"),
              QStringLiteral("#teamPage QPlainTextEdit#activityFeed { background: %1; color: %2; border: none; border-radius: 8px; padding: 6px; font-size: 11px; }")
                  .arg(glass.arg(14), textSecondary));
    q.replace(QStringLiteral("#teamPage QLineEdit, #teamPage QComboBox { background: #222222; color: #ececec; border: 1px solid #2e2e2e; border-radius: 8px; padding: 8px 10px; }"),
              QStringLiteral("#teamPage QLineEdit, #teamPage QComboBox { background: %1; color: %2; border: none; border-radius: 8px; padding: 8px 10px; }")
                  .arg(glass.arg(18), textPrimary));
    q.replace(QStringLiteral("#teamPage QLineEdit:focus, #teamPage QComboBox:focus { border-color: #7c8cff; }"),
              QStringLiteral("#teamPage QLineEdit:focus, #teamPage QComboBox:focus { border: 1px solid %1; }").arg(accent.name()));
    q.replace(QStringLiteral("#teamPage QComboBox QAbstractItemView { background: #222222; color: #ececec; selection-background-color: #333333; }"),
              QStringLiteral("#teamPage QComboBox QAbstractItemView { background: rgba(18,16,18,225); color: %1; border: 1px solid rgba(255,255,255,26); selection-background-color: rgba(%2,%3,%4,80); }")
                  .arg(textPrimary).arg(accent.red()).arg(accent.green()).arg(accent.blue()));
    q.replace(QStringLiteral("#teamPage QLabel#teamIteration { color: #b7a6ff; font-size: 12px; }"),
              QStringLiteral("#teamPage QLabel#teamIteration { color: %1; font-size: 12px; }").arg(accent.name()));
    q.replace(QStringLiteral("#teamPage QLabel#teamSpend { color: #b8b8b8; font-size: 12px; }"),
              QStringLiteral("#teamPage QLabel#teamSpend { color: %1; font-size: 12px; }").arg(textSecondary));
    q.replace(QStringLiteral("#teamPage QLabel#columnWaiting, #teamPage QLabel#columnWorking,\n#teamPage QLabel#columnReview, #teamPage QLabel#columnDone { color: #8a8a8a; }"),
              QStringLiteral("#teamPage QLabel#columnWaiting, #teamPage QLabel#columnWorking,\n#teamPage QLabel#columnReview, #teamPage QLabel#columnDone { color: %1; }").arg(textMuted));
    return q;
}

void clearLayout(QLayout* layout) {
    while (QLayoutItem* item = layout->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
}

} // namespace

TeamPage::TeamPage(QWidget* parent, ModelCatalog* catalog,
                   std::function<void()> pickerOpened, TeamRunner* runner)
    : QWidget(parent), onPickerOpened(pickerOpened), runner_(runner), catalog_(catalog) {
    setObjectName("teamPage");
    setAttribute(Qt::WA_StyledBackground);
    setAutoFillBackground(false);
    setStyleSheet(teamStyle());
    QObject::connect(&lazycoder::ThemeManager::instance(), &lazycoder::ThemeManager::changed,
                     this, [this] { setStyleSheet(teamStyle()); });

    stack_ = new QStackedWidget;
    stack_->addWidget(buildSetup());     // 0
    stack_->addWidget(buildBoard());     // 1
    editor_ = new RoleEditorPage(nullptr, catalog_, pickerOpened);
    stack_->addWidget(editor_);          // 2
    stack_->addWidget(buildRoleChat());  // 3
    chatWorkspace_ = new TeamChatWorkspace(runner_);
    chatWorkspace_->onOpenRole = [this](const QString& roleId) { openRoleChat(roleId); };
    chatWorkspace_->onOpenBoard = [this] { showBoard(); };
    chatWorkspace_->onOpenSetup = [this] {
        refreshProjectsList();
        stack_->setCurrentIndex(0);
    };
    chatWorkspace_->onOpenTicket = [this](const QString& ticketId) {
        showBoard();
        selectTicket(ticketId);
    };
    chatWorkspace_->onNewRole = [this] {
        openEditor(makeRole(QString(), RoleKind::Junior, QString()), true);
    };
    stack_->addWidget(chatWorkspace_);   // 4

    const auto leaveEditor = [this] {
        if (runner_ && runner_->hasProject()) showWorkspace();
        else stack_->setCurrentIndex(0);
    };
    editor_->onCancel = [this, leaveEditor] { leaveEditor(); };
    editor_->onSave = [this, leaveEditor](const Role& role) {
        bool found = false;
        for (Role& r : roles_)
            if (r.id == role.id) { r = role; found = true; }
        if (!found) roles_.append(role);
        RoleStore::save(roles_);
        if (runner_) runner_->syncRoles(roles_);
        rebuildRoles();
        leaveEditor();
    };
    editor_->onDelete = [this, leaveEditor](const QString& id) {
        for (int i = roles_.size() - 1; i >= 0; --i)
            if (roles_[i].id == id) roles_.removeAt(i);
        RoleStore::save(roles_);
        if (runner_) runner_->syncRoles(roles_);
        rebuildRoles();
        leaveEditor();
    };

    roles_ = RoleStore::load();
    if (runner_) runner_->syncRoles(roles_);
    rebuildRoles();
    refreshProjectsList();

    if (runner_) {
        connect(runner_, &TeamRunner::boardChanged, this, [this] {
            refreshProjectsList();
            const int page = stack_->currentIndex();
            if (page == 4) {
                if (chatWorkspace_) chatWorkspace_->refresh();
            } else if (page == 1) {
                refresh();
            }
        });
        connect(runner_, &TeamRunner::chatChanged, this, [this](const QString& roleId) {
            const int page = stack_->currentIndex();
            if (page == 3) {
                // On the chat page the ThreadView is fed by live loop
                // signals; rebuilding the (hidden) board per streamed
                // delta would be pure waste. showBoard() refreshes later.
                if (chatRoleId_ == roleId) refreshChat();
                return;
            }
            if (page == 4) {
                if (chatWorkspace_) chatWorkspace_->refresh();
                return;
            }
            if (page == 1) refresh();
            else if (page == 0) refreshProjectsList();
        });
    }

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

    auto* heading = makeLabel(QStringLiteral("Create team workspace"), QStringLiteral("h1"));
    heading->setAlignment(Qt::AlignHCenter);
    v->addWidget(heading);

    // Existing team workspaces (also mirrored in the sidebar Projects list).
    v->addWidget(makeLabel(QStringLiteral("Your team workspaces"), QStringLiteral("strong")));
    projectsList_ = new QVBoxLayout;
    projectsList_->setSpacing(6);
    v->addLayout(projectsList_);

    workspaceName_ = new QLineEdit;
    workspaceName_->setObjectName(QStringLiteral("workspaceName"));
    workspaceName_->setPlaceholderText(QStringLiteral("Workspace name (shown in the Projects section)"));
    v->addWidget(makeLabel(QStringLiteral("Workspace name"), QStringLiteral("muted")));
    v->addWidget(workspaceName_);

    workspaceFolder_ = new QLineEdit;
    workspaceFolder_->setPlaceholderText(QStringLiteral("Folder for this workspace…"));
    auto* folderRow = new QHBoxLayout;
    folderRow->addWidget(workspaceFolder_, 1);
    auto* browse = makeButton(QStringLiteral("Browse…"));
    folderRow->addWidget(browse);
    v->addWidget(makeLabel(QStringLiteral("Folder"), QStringLiteral("muted")));
    v->addLayout(folderRow);
    QObject::connect(browse, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Choose workspace folder"),
                                                              workspaceFolder_->text());
        if (dir.isEmpty()) return;
        workspaceFolder_->setText(dir);
        if (workspaceName_->text().trimmed().isEmpty())
            workspaceName_->setText(QFileInfo(dir).fileName());
    });

    auto* input = new QPlainTextEdit;
    input->setPlaceholderText(QStringLiteral("Describe the whole project the team should build…"));
    input->setFixedHeight(110);
    v->addWidget(makeLabel(QStringLiteral("Project prompt"), QStringLiteral("muted")));
    v->addWidget(input);

    v->addWidget(makeLabel(QStringLiteral("Team roles — click a role to open its chat after setup"), QStringLiteral("strong")));
    roleGrid_ = new QGridLayout;
    roleGrid_->setSpacing(10);
    v->addLayout(roleGrid_);
    setupError_ = makeLabel(QString(), QStringLiteral("error"));
    setupError_->hide();
    v->addWidget(setupError_);

    auto* make = makeButton(QStringLiteral("Create workspace & make plan"), true);
    v->addWidget(make, 0, Qt::AlignRight);
    v->addStretch();

    QObject::connect(make, &QPushButton::clicked, this, [this, input] {
        const QString problem = teamProblem(roles_);
        setupError_->setText(problem);
        setupError_->setVisible(!problem.isEmpty());
        if (!problem.isEmpty()) return;
        if (!runner_) {
            setupError_->setText(QStringLiteral("Team execution is not available in this host."));
            setupError_->show();
            return;
        }
        QString name = workspaceName_->text().trimmed();
        const QString folder = workspaceFolder_->text().trimmed();
        if (name.isEmpty() && !folder.isEmpty()) name = QFileInfo(folder).fileName();
        QString error;
        if (!runner_->createProject(name, folder, input->toPlainText(), &error)) {
            setupError_->setText(error);
            setupError_->show();
            return;
        }
        selected_ = -1;
        if (detail_) detail_->hide();
        refresh();
        showWorkspace();
    });

    auto* h = new QHBoxLayout(page);
    h->addStretch(1);
    h->addWidget(inner, 8);
    h->addStretch(1);

    auto* area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setWidget(page);
    return area;
}

QWidget* TeamPage::buildBoard() {
    auto* page = new QWidget;
    auto* pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(12);

    emptyState_ = new QWidget(page);
    emptyState_->setObjectName(QStringLiteral("teamEmptyState"));
    auto* emptyLayout = new QVBoxLayout(emptyState_);
    emptyLayout->setContentsMargins(0, 0, 0, 0);
    emptyLayout->setSpacing(12);
    emptyLayout->addStretch();
    auto* emptyLabel = makeLabel(
        QStringLiteral("No team project open — create one to let a tech lead plan tickets and the team work them."),
        QStringLiteral("emptyLine"));
    emptyLabel->setAlignment(Qt::AlignCenter);
    emptyLabel->setObjectName(QStringLiteral("emptyStateLabel"));
    auto* emptyNew = makeButton(QStringLiteral("New project"), true);
    emptyNew->setObjectName(QStringLiteral("emptyNewProjectButton"));
    QObject::connect(emptyNew, &QPushButton::clicked, this, [this] {
        refreshProjectsList();
        stack_->setCurrentIndex(0);
    });
    emptyLayout->addWidget(emptyLabel, 0, Qt::AlignHCenter);
    emptyLayout->addWidget(emptyNew, 0, Qt::AlignHCenter);
    emptyLayout->addStretch();
    pageLayout->addWidget(emptyState_, 1);
    emptyState_->hide();

    boardContent_ = new QWidget(page);
    auto* v = new QVBoxLayout(boardContent_);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(12);
    pageLayout->addWidget(boardContent_, 1);

    auto* header = new QHBoxLayout;
    boardTitle_ = makeLabel(QStringLiteral("Team board"), QStringLiteral("h1"));
    boardTitle_->setObjectName(QStringLiteral("teamName"));
    header->addWidget(boardTitle_);
    headerFolder_ = new QLabel;
    headerFolder_->setObjectName(QStringLiteral("teamFolder"));
    header->addWidget(headerFolder_);
    header->addSpacing(10);
    auto* viewSwitch = new lazycoder::GlassSegmentedControl(
        QStringList{QStringLiteral("Board"), QStringLiteral("Network")}, 28);
    viewSwitch->setObjectName(QStringLiteral("teamViewSwitch"));
    viewSwitch->setToolTip(QStringLiteral("Switch between the ticket board and the live team network"));
    header->addWidget(viewSwitch);
    header->addStretch();
    headerState_ = new QLabel;
    headerState_->setObjectName(QStringLiteral("teamState"));
    header->addWidget(headerState_);
    progress_ = new QLabel;
    progress_->setObjectName(QStringLiteral("teamProgress"));
    header->addWidget(progress_);
    iterationLabel_ = new QLabel;
    iterationLabel_->setObjectName(QStringLiteral("teamIteration"));
    header->addWidget(iterationLabel_);
    spendLabel_ = new QLabel;
    spendLabel_->setObjectName(QStringLiteral("teamSpend"));
    header->addWidget(spendLabel_);
    resumeStopBtn_ = makeButton(QStringLiteral("Resume"));
    resumeStopBtn_->setObjectName(QStringLiteral("teamResumeStopButton"));
    resumeStopBtn_->hide();
    header->addWidget(resumeStopBtn_);
    raiseLimitBtn_ = makeButton(QStringLiteral("Raise limit"));
    raiseLimitBtn_->setObjectName(QStringLiteral("teamRaiseLimitButton"));
    raiseLimitBtn_->hide();
    header->addWidget(raiseLimitBtn_);
    pauseBtn_ = makeButton(QStringLiteral("Pause"));
    pauseBtn_->setObjectName(QStringLiteral("teamPauseButton"));
    auto* back = makeButton(QStringLiteral("New project"));
    back->setObjectName(QStringLiteral("teamNewProjectButton"));
    header->addWidget(pauseBtn_);
    header->addWidget(back);
    v->addLayout(header);

    QObject::connect(pauseBtn_, &QPushButton::clicked, this, [this] {
        if (runner_) runner_->setPaused(!runner_->paused());
    });
    QObject::connect(back, &QPushButton::clicked, this, [this] {
        refreshProjectsList();
        stack_->setCurrentIndex(0);
    });

    // The master prompt this workspace was created from.
    masterPrompt_ = makeLabel(QString(), QStringLiteral("teamGoal"));
    masterPrompt_->setWordWrap(true);
    v->addWidget(masterPrompt_);

    // Role strip: click a role to open its live chat.
    rolesStrip_ = new QHBoxLayout;
    rolesStrip_->setSpacing(8);
    v->addLayout(rolesStrip_);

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
        if (!runner_ || runner_->planning()) return;
        if (runner_->paused()) runner_->setPaused(false);
        else if (runner_->stage() == 0 && runner_->tickets().isEmpty()) runner_->makePlan();
        else runner_->approveAndStart();
    });
    QObject::connect(bannerAlt_, &QPushButton::clicked, this, [this] { stack_->setCurrentIndex(0); });

    auto* body = new QHBoxLayout;
    body->setSpacing(12);
    for (int i = 0; i < 4; ++i) {
        auto* col = new QVBoxLayout;
        columnTitles_[i] = new QLabel;
        columnTitles_[i]->setObjectName(i == 0 ? QStringLiteral("columnWaiting")
                                               : i == 1 ? QStringLiteral("columnWorking")
                                                : i == 2 ? QStringLiteral("columnReview")
                                                         : QStringLiteral("columnDone"));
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
    d->setSpacing(8);
    detailTitle_ = makeLabel(QString(), QStringLiteral("detailTitle"));
    detailMeta_ = makeLabel(QString(), QStringLiteral("detailMeta"));
    detailGoal_ = makeLabel(QString(), QStringLiteral("detailGoal"));
    detailCheck_ = makeLabel(QString(), QStringLiteral("detailCheck"));
    detailActivity_ = makeLabel(QString(), QStringLiteral("detailActivity"));
    detailFeedback_ = makeLabel(QString(), QStringLiteral("detailFeedback"));
    detailDiff_ = new QPlainTextEdit;
    detailDiff_->setObjectName(QStringLiteral("diff"));
    detailDiff_->setReadOnly(true);
    detailDiff_->setMinimumHeight(80);
    auto* openChat = makeButton(QStringLiteral("Open role chat"));
    auto* escalate = makeButton(QStringLiteral("Send to senior"));
    detailRetry_ = makeButton(QStringLiteral("Retry"), true);
    detailRetry_->setObjectName(QStringLiteral("retryDetailButton"));
    auto* close = makeButton(QStringLiteral("Close"));
    d->addWidget(detailTitle_);
    d->addWidget(detailMeta_);
    d->addWidget(detailGoal_);
    d->addWidget(detailCheck_);
    d->addWidget(detailActivity_);
    d->addWidget(detailFeedback_);
    d->addWidget(detailDiff_, 1);
    d->addWidget(detailRetry_);
    d->addWidget(openChat);
    d->addWidget(escalate);
    d->addWidget(close);
    detail_->hide();

    auto* rightHolder = new QWidget;
    rightHolder->setFixedWidth(300);
    auto* rightLayout = new QVBoxLayout(rightHolder);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(10);
    rightLayout->addWidget(detail_);
    auto* checksPanel = new QFrame;
    checksPanel->setObjectName(QStringLiteral("panel"));
    auto* checksLayout = new QVBoxLayout(checksPanel);
    checksLayout->setContentsMargins(12, 10, 12, 10);
    checksLayout->setSpacing(6);
    auto* checksTitle = makeLabel(QStringLiteral("Acceptance checks"), QStringLiteral("strong"));
    checksFeed_ = new QPlainTextEdit;
    checksFeed_->setObjectName(QStringLiteral("acceptanceChecksFeed"));
    checksFeed_->setReadOnly(true);
    checksFeed_->setMaximumHeight(130);
    checksLayout->addWidget(checksTitle);
    checksLayout->addWidget(checksFeed_);
    rightLayout->addWidget(checksPanel);
    contextPanel_ = new QFrame;
    contextPanel_->setObjectName(QStringLiteral("panel"));
    auto* contextLayout = new QVBoxLayout(contextPanel_);
    contextLayout->setContentsMargins(12, 10, 12, 10);
    contextLayout->setSpacing(6);
    auto* contextTitle = makeLabel(QStringLiteral("Shared context"), QStringLiteral("strong"));
    contextSummary_ = makeLabel(QString(), QStringLiteral("muted"));
    contextSummary_->setObjectName(QStringLiteral("teamContextSummary"));
    contextNotes_ = makeLabel(QString(), QStringLiteral("muted"));
    contextNotes_->setObjectName(QStringLiteral("teamContextNotes"));
    contextLayout->addWidget(contextTitle);
    contextLayout->addWidget(contextSummary_);
    contextLayout->addWidget(contextNotes_);
    rightLayout->addWidget(contextPanel_);
    auto* activityPanel = new QFrame;
    activityPanel->setObjectName(QStringLiteral("panel"));
    activityPanel->setFixedWidth(300);
    auto* activityLayout = new QVBoxLayout(activityPanel);
    activityLayout->setContentsMargins(12, 10, 12, 10);
    activityLayout->setSpacing(6);
    auto* activityTitle = makeLabel(QStringLiteral("Activity"), QStringLiteral("strong"));
    reportLabel_ = makeLabel(QString(), QStringLiteral("muted"));
    reportLabel_->setObjectName(QStringLiteral("teamReport"));
    reportLabel_->setWordWrap(true);
    activityFeed_ = new QPlainTextEdit;
    activityFeed_->setObjectName(QStringLiteral("activityFeed"));
    activityFeed_->setReadOnly(true);
    activityFeed_->setMinimumHeight(120);
    activityLayout->addWidget(activityTitle);
    activityLayout->addWidget(reportLabel_);
    activityLayout->addWidget(activityFeed_, 1);
    rightLayout->addWidget(activityPanel, 1);
    body->addWidget(rightHolder);
    auto* boardBody = new QWidget;
    auto* boardBodyLayout = new QVBoxLayout(boardBody);
    boardBodyLayout->setContentsMargins(0, 0, 0, 0);
    boardBodyLayout->setSpacing(0);
    boardBodyLayout->addLayout(body, 1);

    boardViews_ = new QStackedWidget;
    boardViews_->setObjectName(QStringLiteral("teamBoardViews"));
    boardViews_->addWidget(boardBody);
    network_ = new TeamNetworkView;
    network_->onOpenRoleChat = [this](const QString& roleId) { openRoleChat(roleId); };
    network_->onEditRole = [this](const QString& roleId) {
        const QVector<Role> allRoles = runner_ ? runner_->roles() : roles_;
        for (const Role& role : allRoles) {
            if (role.id != roleId) continue;
            openEditor(role, false);
            break;
        }
    };
    network_->onRetryTicket = [this](const QString& ticketId) {
        if (runner_) runner_->retryTicket(ticketId);
    };
    boardViews_->addWidget(network_);
    v->addWidget(boardViews_, 1);
    QObject::connect(viewSwitch, &lazycoder::GlassSegmentedControl::currentIndexChanged,
                     this, [this](int index) {
                         if (!boardViews_) return;
                         boardViews_->setCurrentIndex(index);
                         if (index == 1) refreshNetwork();
                     });

    QObject::connect(close, &QPushButton::clicked, this, [this] {
        detail_->hide();
        selected_ = -1;
        selectedTicketId_.clear();
    });
    QObject::connect(detailRetry_, &QPushButton::clicked, this, [this] {
        if (!runner_ || selectedTicketId_.isEmpty()) return;
        runner_->retryTicket(selectedTicketId_);
    });
    QObject::connect(resumeStopBtn_, &QPushButton::clicked, this, [this] {
        if (runner_) runner_->resumeAfterStop();
    });
    QObject::connect(raiseLimitBtn_, &QPushButton::clicked, this, [this] {
        if (!runner_) return;
        const QString reason = runner_->stopReason();
        int maxIter = runner_->maxIterations();
        double cost = runner_->costCapUsd();
        int minutes = runner_->timeCapMinutes();
        if (reason.contains(QStringLiteral("iterations"), Qt::CaseInsensitive)
            || reason.contains(QStringLiteral("improvement"), Qt::CaseInsensitive))
          maxIter = runner_->iteration() + 10;
        if (reason.contains(QStringLiteral("Cost cap"), Qt::CaseInsensitive) && cost > 0) cost *= 2.0;
        if (reason.contains(QStringLiteral("Time cap"), Qt::CaseInsensitive)) minutes += 30;
        runner_->setLimits(maxIter, cost, minutes);
        runner_->resumeAfterStop();
    });
    QObject::connect(openChat, &QPushButton::clicked, this, [this] {
        if (selected_ < 0 || !runner_) return;
        const QVector<Ticket>& tickets = runner_->tickets();
        if (selected_ < tickets.size() && !tickets.at(selected_).roleId.isEmpty())
            openRoleChat(tickets.at(selected_).roleId);
    });
    QObject::connect(escalate, &QPushButton::clicked, this, [this] {
        if (selected_ < 0 || !runner_) return;
        const QVector<Ticket>& tickets = runner_->tickets();
        if (selected_ >= tickets.size()) return;
        QString seniorId;
        for (const Role& role : roles_)
            if (role.kind == RoleKind::Senior) seniorId = role.id;
        if (seniorId.isEmpty())
            for (const Role& role : roles_)
                if (role.kind == RoleKind::Lead) seniorId = role.id;
        if (!seniorId.isEmpty()) runner_->reassignTicket(tickets.at(selected_).id, seniorId);
    });

    // Board prompt bar: give the team new work at any time.
    boardPrompt_ = new QLineEdit;
    boardPrompt_->setPlaceholderText(
        QStringLiteral("Tell the Project Manager what to do..."));
    auto* sendPrompt = makeButton(QStringLiteral("Send to PM"), true);
    pmChip_ = makeLabel(QStringLiteral("PM is thinking..."));
    pmChip_->hide();
    auto* promptRow = new QHBoxLayout;
    promptRow->addWidget(boardPrompt_, 1);
    promptRow->addWidget(sendPrompt);
    promptRow->addWidget(pmChip_);
    v->addLayout(promptRow);
    const auto sendBoardPrompt = [this] {
        if (!runner_ || boardPrompt_->text().trimmed().isEmpty()) return;
        runner_->submitProjectPrompt(boardPrompt_->text());
        boardPrompt_->clear();
        if (pmChip_) pmChip_->show();
    };
    QObject::connect(sendPrompt, &QPushButton::clicked, this, sendBoardPrompt);
    QObject::connect(boardPrompt_, &QLineEdit::returnPressed, this, sendBoardPrompt);

    return page;
}

QWidget* TeamPage::buildRoleChat() {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(10);

    auto* head = new QHBoxLayout;
    auto* back = makeButton(QStringLiteral("← Team chat"));
    back->setObjectName(QStringLiteral("roleChatBack"));
    chatTitle_ = makeLabel(QString(), QStringLiteral("h1"));
    chatTitle_->setObjectName(QStringLiteral("roleChatTitle"));
    auto* board = makeButton(QStringLiteral("▦ Board"));
    board->setObjectName(QStringLiteral("roleChatBoardButton"));
    board->hide();
    head->addWidget(back);
    head->addWidget(chatTitle_);
    head->addStretch();
    head->addWidget(board);
    v->addLayout(head);
    QObject::connect(back, &QPushButton::clicked, this, [this] { showWorkspace(); });
    QObject::connect(board, &QPushButton::clicked, this, [this] { showBoard(); });

    chatActivity_ = makeLabel(QString(), QStringLiteral("muted"));
    v->addWidget(chatActivity_);

    // Same ThreadView + Composer as ordinary chats: bubbles, tool rows,
    // worked-for/stopped states, mode pills and the model chip.
    thread_ = new ThreadView(page);
    v->addWidget(thread_, 1);

    composer_ = new Composer(page, true);
    composer_->setPlaceholder(
        QStringLiteral("Ask this role anything about the project — changes are handed to whoever owns them…"));
    if (catalog_) composer_->setModelCatalog(catalog_);
    // Same centered stretch host as ordinary chats (MainWindow task view):
    // dominant stretch on the composer so it fills up to the cap — thread
    // column width + chatContentExtra — instead of shrinking to its hint.
    composer_->setMaximumWidth(941);
    auto* composerRow = new QHBoxLayout;
    composerRow->setContentsMargins(0, 0, 0, 0);
    composerRow->setSpacing(0);
    composerRow->addStretch(1);
    composerRow->addWidget(composer_, 100);
    composerRow->addStretch(1);
    v->addLayout(composerRow);
    QObject::connect(thread_, &ThreadView::columnWidthChanged, this, [this](int width) {
        if (composer_ && width > 0)
            composer_->setMaximumWidth(width + lazycoder::metrics::chatContentExtra);
    });

    QObject::connect(thread_, &ThreadView::continueRequested, this, [this](const Message&) {
        if (runner_ && !chatRoleId_.isEmpty())
            runner_->submitToRole(chatRoleId_, QStringLiteral("Continue with the current task."));
        refreshChat();
    });
    QObject::connect(thread_, &ThreadView::retryRequested, this, [this] {
        if (runner_ && !chatRoleId_.isEmpty())
            runner_->submitToRole(chatRoleId_, QStringLiteral("Please retry the last request."));
        refreshChat();
    });
    QObject::connect(thread_, &ThreadView::copyRequested, this, [](const QString& text) {
        QApplication::clipboard()->setText(text);
    });
    QObject::connect(thread_, &ThreadView::fileOpenRequested, this, [this](const QString& path) {
        const QString absolute =
            QFileInfo(path).isAbsolute()
                ? path
                : (runner_ && runner_->hasProject() ? runner_->project().folder + QLatin1Char('/') + path : path);
        QDesktopServices::openUrl(QUrl::fromLocalFile(absolute));
    });

    QObject::connect(composer_, &Composer::submitted, this,
                     [this](const QString& content, const QString& mode, const QJsonArray&) {
                         if (!runner_ || chatRoleId_.isEmpty() || content.trimmed().isEmpty()) return;
                         runner_->submitToRole(chatRoleId_, content, mode);
                         refreshChat();
                     });
    QObject::connect(composer_, &Composer::stopRequested, this, [this] {
        if (runner_ && !chatRoleId_.isEmpty()) runner_->interruptRole(chatRoleId_);
        refreshChat();
    });
    QObject::connect(composer_, &Composer::providerModelSelected, this,
                     [this](const QString&, const QString& model) {
                         Role* role = nullptr;
                         for (Role& r : roles_)
                             if (r.id == chatRoleId_) role = &r;
                         if (!role || model.trimmed().isEmpty()) return;
                         role->modelId = model;
                         role->modelLabel = model;
                         RoleStore::save(roles_);
                         if (runner_) {
                             runner_->syncRoles(roles_);
                             refreshComposerForRole(*role);
                         }
                         rebuildRoles();
                     });
    QObject::connect(composer_, &Composer::reasoningChanged, this, [this](const QString& level) {
        for (Role& r : roles_)
            if (r.id == chatRoleId_) r.effort = level;
        RoleStore::save(roles_);
        if (runner_) runner_->syncRoles(roles_);
    });
    QObject::connect(composer_, &Composer::permissionsChanged, this,
                     [this](bool read, bool write, bool commands) {
                         if (lazycoder::AppSettings* live = runner_ ? runner_->liveSettings() : nullptr) {
                             live->permissionRead = read;
                             live->permissionWrite = write;
                             live->permissionCommands = commands;
                         }
                     });
    QObject::connect(composer_, &Composer::modelPickerOpened, this, [this] {
        if (onPickerOpened) onPickerOpened();
    });
    return page;
}

void TeamPage::rebuildRoles() {
    if (!roleGrid_) return;
    clearLayout(roleGrid_);
    for (int c = 0; c < 3; ++c) roleGrid_->setColumnStretch(c, 1);

    int n = 0;
    for (const Role& role : roles_) {
        auto* card = new RoleCard(role, false);
        QObject::connect(card, &QAbstractButton::clicked, this,
                         [this, role] { openEditor(role, false); });
        roleGrid_->addWidget(card, n / 3, n % 3);
        ++n;
    }
    auto* add = new RoleCard(Role(), true);
    QObject::connect(add, &QAbstractButton::clicked, this, [this] {
        openEditor(makeRole(QString(), RoleKind::Junior, QString()), true);
    });
    roleGrid_->addWidget(add, n / 3, n % 3);
    if (setupError_) setupError_->hide();
}

void TeamPage::openEditor(const Role& role, bool isNew) {
    editor_->edit(role, isNew);
    stack_->setCurrentIndex(2);
}

void TeamPage::refreshProjectsList() {
    if (!projectsList_) return;
    clearLayout(projectsList_);
    const QVector<TeamProject> projects = runner_ ? runner_->projects() : QVector<TeamProject>{};
    if (projects.isEmpty()) {
        projectsList_->addWidget(makeLabel(
            QStringLiteral("No team workspaces yet — create one below. It will also appear in the sidebar Projects section."),
            QStringLiteral("muted")));
        return;
    }
    for (const TeamProject& project : projects) {
        auto* row = new QWidget;
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* label = makeLabel(QStringLiteral("%1\n%2").arg(project.name, project.folder), QStringLiteral("muted"));
        auto* open = makeButton(QStringLiteral("Open"));
        layout->addWidget(label, 1);
        layout->addWidget(open);
        projectsList_->addWidget(row);
        QObject::connect(open, &QPushButton::clicked, this, [this, id = project.id] {
            if (runner_ && runner_->openProject(id)) {
                selected_ = -1;
                if (detail_) detail_->hide();
                refresh();
                showWorkspace();
            }
        });
    }
}

void TeamPage::showWorkspace() {
    if (!stack_ || !runner_) {
        if (stack_) stack_->setCurrentIndex(0);
        return;
    }
    if (!runner_->hasProject()) {
        const QVector<TeamProject> projects = runner_->projects();
        int pick = -1;
        QDateTime best;
        for (int i = 0; i < projects.size(); ++i) {
            const TeamProject& p = projects.at(i);
            if (!QFileInfo(p.folder).isDir()) continue;
            if (pick < 0) pick = i;
            if (p.startedAt.isValid() && (!best.isValid() || p.startedAt > best)) {
                best = p.startedAt;
                pick = i;
            }
        }
        if (pick >= 0) runner_->openProject(projects.at(pick).id);
    }
    if (!runner_->hasProject()) {
        refreshProjectsList();
        stack_->setCurrentIndex(0);
        return;
    }
    if (chatWorkspace_) {
        chatWorkspace_->setActiveRole(QString());
        chatWorkspace_->refresh();
    }
    stack_->setCurrentIndex(4);
}

void TeamPage::showBoard() {
    refresh();
    stack_->setCurrentIndex(1);
}

void TeamPage::showRoleChat(const QString& roleId) {
    openRoleChat(roleId);
}

void TeamPage::openRoleChat(const QString& roleId) {
    chatRoleId_ = roleId;
    renderedSig_.clear();
    renderedExtra_ = 0;
    if (chatWorkspace_) chatWorkspace_->setActiveRole(roleId);
    wireRoleLoop(roleId);
    if (runner_) {
        if (const Role* role = runner_->roleById(roleId)) refreshComposerForRole(*role);
    }
    stack_->setCurrentIndex(3);
    refreshChat();
    if (composer_) composer_->focusInput();
}

void TeamPage::refreshChat() {
    if (!runner_ || !thread_ || chatRoleId_.isEmpty()) return;
    const Role* role = runner_->roleById(chatRoleId_);
    if (!role) return;
    chatTitle_->setText(role->name);
    chatActivity_->setText(QStringLiteral("%1 · %2 — %3")
                               .arg(roleKindName(role->kind),
                                    role->modelLabel.isEmpty() ? role->modelId : role->modelLabel,
                                    runner_->roleActivity(chatRoleId_)));
    const bool running = runner_->roleRunning(chatRoleId_);
    if (composer_) composer_->setBusy(running);
    if (composer_ && thread_->contentWidth() > 0)
        composer_->setMaximumWidth(thread_->contentWidth() + lazycoder::metrics::chatContentExtra);
    if (running) {
        // Live loop signals drive the view. If we opened mid-turn, seed the
        // placeholder with the buffered streaming tail (assistantStarted
        // already fired for this request before we wired up).
        const QString requestId = runner_->currentRequestId(chatRoleId_);
        if (!requestId.isEmpty() && !thread_->hasLiveAssistant(requestId)) {
            thread_->beginAssistant(requestId, QString());
            const QString buffered = runner_->streamingText(chatRoleId_);
            if (!buffered.isEmpty()) thread_->appendText(requestId, buffered);
        }
        return;
    }
    const Session* session = runner_->roleSession(chatRoleId_);
    if (!session) return;
    QString sig = session->id + QLatin1Char('|') + QString::number(session->messages.size()) +
                  QLatin1Char('|') + QString::number(session->updatedAt);
    if (!session->messages.isEmpty()) {
        const Message& last = session->messages.last();
        sig += QLatin1Char('|') + last.id + QLatin1Char('|') + QString::number(qHash(last.content));
    }
    if (sig != renderedSig_) {
        // Store changed: ThreadView rebuilds from the persisted session
        // (its own signature guard mirrors this one), so synthetic
        // routing/status lines must be re-appended from scratch.
        thread_->setSession(*session);
        renderedSig_ = sig;
        renderedExtra_ = 0;
    }
    const QStringList extras = runner_->extraLog(chatRoleId_);
    for (int i = renderedExtra_; i < extras.size(); ++i) appendSynthetic(extras.at(i));
    renderedExtra_ = extras.size();
}

void TeamPage::appendSynthetic(const QString& line) {
    if (!thread_ || line.isEmpty()) return;
    if (line.startsWith(QStringLiteral("You: "))) {
        Message message;
        message.id = QStringLiteral("team-extra-%1").arg(++synthCounter_);
        message.role = QStringLiteral("user");
        message.content = line.mid(5);
        message.createdAt = QDateTime::currentMSecsSinceEpoch();
        thread_->appendUserMessage(message);
        return;
    }
    const QString requestId = QStringLiteral("team-synth-%1").arg(++synthCounter_);
    thread_->beginAssistant(requestId, requestId);
    thread_->appendText(requestId, line);
    thread_->finishAssistant(requestId);
}

void TeamPage::wireRoleLoop(const QString& roleId) {
    if (!runner_ || wiredRoles_.contains(roleId)) return;
    AgentLoop* loop = runner_->loopFor(roleId);
    if (!loop) return;
    wiredRoles_.insert(roleId);
    const auto isCurrent = [this, roleId] { return chatRoleId_ == roleId && stack_->currentIndex() == 3; };
    connect(loop, &AgentLoop::userMessageAdded, this, [this, isCurrent](const QString&, const Message& message) {
        if (isCurrent() && thread_) thread_->appendUserMessage(message);
    });
    connect(loop, &AgentLoop::assistantStarted, this,
            [this, isCurrent](const QString&, const QString& requestId, const QString& messageId) {
                if (isCurrent() && thread_) thread_->beginAssistant(requestId, messageId);
            });
    connect(loop, &AgentLoop::textDelta, this, [this, isCurrent](const QString& requestId, const QString& delta) {
        if (isCurrent() && thread_) thread_->appendText(requestId, delta);
    });
    connect(loop, &AgentLoop::reasoningDelta, this,
            [this, isCurrent](const QString& requestId, const QString& delta) {
                if (isCurrent() && thread_) thread_->appendReasoning(requestId, delta);
            });
    connect(loop, &AgentLoop::toolStarted, this, [this, isCurrent](const QString& requestId, const ToolCall& call) {
        if (isCurrent() && thread_) thread_->toolStarted(requestId, call);
    });
    connect(loop, &AgentLoop::toolFinished, this,
            [this, isCurrent](const QString& requestId, const ToolCall& call) {
                if (isCurrent() && thread_) thread_->toolFinished(requestId, call);
            });
    connect(loop, &AgentLoop::retryStatus, this,
            [this, isCurrent](const QString& requestId, int attempt, const QString& message, qint64 delayMs) {
                if (isCurrent() && thread_) thread_->retryStatus(requestId, attempt, message, delayMs);
            });
    connect(loop, &AgentLoop::turnFinished, this, [this, isCurrent](const QString&, const QString& requestId) {
        if (isCurrent() && thread_) {
            thread_->finishAssistant(requestId);
            refreshChat();
        }
    });
    connect(loop, &AgentLoop::turnFailed, this,
            [this, isCurrent](const QString&, const QString& requestId, const QString& message, bool) {
                if (isCurrent() && thread_) {
                    thread_->failAssistant(requestId, message);
                    refreshChat();
                }
            });
    connect(loop, &AgentLoop::systemNote, this, [this, isCurrent](const QString&, const QString& text) {
        if (isCurrent()) appendSynthetic(text);
    });
}

void TeamPage::refreshComposerForRole(const Role& role) {
    if (!composer_) return;
    const lazycoder::ModelPickerData snapshot = catalog_ ? catalog_->snapshot() : lazycoder::ModelPickerData{};
    const TeamRoleEngine engine = resolveTeamRoleEngine(role, snapshot);
    composer_->setEngineState(engine.engine,
                              engine.engine == QStringLiteral("local")
                                  ? engine.model
                                  : QString(), {},
                              engine.engine == QStringLiteral("claude") ? engine.model : QString(),
                              engine.engine == QStringLiteral("opencode") ? engine.model : QString(),
                              engine.engine == QStringLiteral("antigravity") ? engine.model : QString(), false,
                              role.effort.isEmpty() ? QStringLiteral("auto") : role.effort);
    if (lazycoder::AppSettings* live = runner_ ? runner_->liveSettings() : nullptr) {
        composer_->setPermissions(live->permissionRead, live->permissionWrite, live->permissionCommands);
        composer_->setSendKey(live->sendKey);
    }
    if (const Session* session = runner_ ? runner_->roleSession(role.id) : nullptr)
        composer_->setMode(session->mode == QStringLiteral("ask") ? QStringLiteral("ask")
                                                                  : QStringLiteral("agent"));
    composer_->setPlaceholder(
        QStringLiteral("Ask %1 anything about the project — changes are handed to whoever owns them…")
            .arg(role.name));
    composer_->setBusy(runner_ && runner_->roleRunning(role.id));
    // The chip label is fed separately from the engine state.
    QString display = lazycoder::houseDisplayForModel(engine.model);
    if (display.isEmpty()) display = engine.model.isEmpty() ? role.modelLabel : engine.model;
    composer_->setModelLabel(display.isEmpty() ? QStringLiteral("No model") : display, true);
    // CLI-engine turns carry the role prompt prepended to the user content;
    // hide that plumbing from the bubbles (store content stays intact).
    if (thread_) thread_->setStripUserPrefix(role.prompt);
}

QString TeamPage::stateText() const
{
    if (!runner_ || !runner_->hasProject()) return QStringLiteral("No project");
    if (runner_->planning()) return QStringLiteral("Planning");
    if (runner_->paused()) return QStringLiteral("Paused");
    switch (runner_->stage()) {
    case 0: return QStringLiteral("Planned");
    case 1: return QStringLiteral("Running");
    case 2: return QStringLiteral("Paused");
    case 3: return QStringLiteral("Finished");
    default: return QStringLiteral("Planned");
    }
}

void TeamPage::refreshNetwork()
{
    const QVector<Role> allRoles = runner_ ? runner_->roles() : roles_;
    TeamNetworkModel model;
    const bool hasProject = runner_ && runner_->hasProject();
    if (hasProject) {
        model.projectName = runner_->project().name;
        const QString notesPath = runner_->project().folder + QStringLiteral("/.lazycoder/team/notes.jsonl");
        lazycoder::team::LocalBackend backend(notesPath);
        const QVector<lazycoder::team::Note> notes = backend.allNotes();
        const int start = qMax(0, notes.size() - 40);
        for (int i = start; i < notes.size(); ++i) {
            const lazycoder::team::Note& n = notes.at(i);
            model.notes.append({n.role, n.kind, n.summary, n.taskId});
        }
    }
    for (const Role& role : allRoles) {
        TeamNetworkRole info;
        info.id = role.id;
        info.name = role.name;
        if (role.id == QStringLiteral("pm")) info.kind = QStringLiteral("pm");
        else if (role.kind == RoleKind::Lead) info.kind = QStringLiteral("lead");
        else if (role.kind == RoleKind::Senior) info.kind = QStringLiteral("senior");
        else if (role.kind == RoleKind::Manager) info.kind = QStringLiteral("manager");
        else info.kind = QStringLiteral("junior");
        info.model = role.modelLabel.isEmpty() ? role.modelId : role.modelLabel;
        info.state = runner_ ? runner_->roleState(role.id) : QStringLiteral("idle");
        info.activity = runner_ ? runner_->roleActivity(role.id) : QString();
        info.ticketId = runner_ ? runner_->roleCurrentTicket(role.id) : QString();
        model.roles.append(info);
    }
    if (hasProject) {
        for (const Ticket& t : runner_->tickets()) {
            TeamNetworkTicket info;
            info.id = t.id;
            info.title = t.title;
            info.roleId = t.roleId;
            info.owner = t.owner;
            switch (t.status) {
            case TicketStatus::Waiting: info.status = QStringLiteral("Waiting"); break;
            case TicketStatus::Working: info.status = QStringLiteral("Working"); break;
            case TicketStatus::Review: info.status = QStringLiteral("Review"); break;
            case TicketStatus::Done: info.status = QStringLiteral("Done"); break;
            case TicketStatus::Blocked: info.status = QStringLiteral("Blocked"); break;
            case TicketStatus::Failed: info.status = QStringLiteral("Failed"); break;
            }
            model.tickets.append(info);
        }
    }
    model.pmThinking = hasProject && (runner_->planning() || runner_->roleRunning(QStringLiteral("pm")));
    if (network_) network_->setModel(model);

    if (contextPanel_) {
        contextPanel_->setVisible(hasProject);
        if (hasProject) {
            const bool any = !model.notes.isEmpty();
            if (contextSummary_) {
                contextSummary_->setText(any
                    ? QStringLiteral("%1 note%2 shared with every role")
                          .arg(model.notes.size())
                          .arg(model.notes.size() == 1 ? QString() : QStringLiteral("s"))
                    : QStringLiteral("No shared notes yet — roles add decisions, interfaces and gotchas here as they work."));
            }
            if (contextNotes_) {
                QStringList lines;
                for (int i = model.notes.size() - 1; i >= 0 && lines.size() < 3; --i) {
                    const TeamNetworkNote& n = model.notes.at(i);
                    lines << QStringLiteral("• [%1] %2 — %3")
                                 .arg(n.kind.isEmpty() ? QStringLiteral("note") : n.kind,
                                      n.role.isEmpty() ? QStringLiteral("team") : n.role,
                                      n.summary.left(120));
                }
                contextNotes_->setText(lines.join(QStringLiteral("\n")));
            }
        }
    }

    if (reportLabel_) {
        int working = 0, review = 0, blocked = 0, done = 0;
        if (hasProject) {
            for (const TeamNetworkTicket& t : model.tickets) {
                if (t.status == QStringLiteral("Working")) ++working;
                else if (t.status == QStringLiteral("Review")) ++review;
                else if (t.status == QStringLiteral("Blocked") || t.status == QStringLiteral("Failed")) ++blocked;
                else if (t.status == QStringLiteral("Done")) ++done;
            }
        }
        QStringList parts;
        if (!hasProject) {
            parts << QStringLiteral("No team workspace open");
        } else {
            parts << QStringLiteral("%1 of %2 tickets done").arg(done).arg(model.tickets.size());
            if (working) parts << QStringLiteral("%1 working").arg(working);
            if (review) parts << QStringLiteral("%1 in review").arg(review);
            if (blocked) parts << QStringLiteral("%1 blocked").arg(blocked);
            if (!model.notes.isEmpty()) parts << QStringLiteral("%1 shared notes").arg(model.notes.size());
            if (runner_->paused()) parts << QStringLiteral("paused");
            if (!runner_->stopReason().isEmpty()) parts << QStringLiteral("needs you: ") + runner_->stopReason().left(120);
            else if (!runner_->waitingReason().isEmpty()) parts << QStringLiteral("waiting on: ") + runner_->waitingReason().left(120);
        }
        reportLabel_->setText(parts.join(QStringLiteral(" · ")));
    }
}

void TeamPage::refreshActivityFeed()
{
    if (!activityFeed_) return;
    const QStringList feed = runner_ ? runner_->activityFeed() : QStringList{};
    if (feed.isEmpty()) {
        activityFeed_->setPlainText(QStringLiteral("No hand-offs yet."));
        return;
    }
    activityFeed_->setPlainText(feed.join(QLatin1Char('\n')));
    activityFeed_->verticalScrollBar()->setValue(activityFeed_->verticalScrollBar()->maximum());
}

void TeamPage::selectTicket(const QString& ticketId)
{
    if (!runner_) return;
    const QVector<Ticket>& tickets = runner_->tickets();
    for (int i = 0; i < tickets.size(); ++i) {
        if (tickets.at(i).id == ticketId) {
            showDetail(i);
            return;
        }
    }
}

void TeamPage::refresh() {
    // Role strip (click a role to open its chat), ordered PM / Tech lead /
    // Senior / Juniors with model, state, current ticket, tokens and cost.
    if (rolesStrip_) {
        clearLayout(rolesStrip_);
        QVector<Role> allRoles = runner_ ? runner_->roles() : roles_;
        const auto rank = [](const Role& role) {
            if (role.id == QStringLiteral("pm") || role.kind == RoleKind::Manager) return 0;
            if (role.kind == RoleKind::Lead) return 1;
            if (role.kind == RoleKind::Senior) return 2;
            return 3;
        };
        std::stable_sort(allRoles.begin(), allRoles.end(),
                         [&rank](const Role& a, const Role& b) { return rank(a) < rank(b); });
        for (const Role& role : allRoles) {
            QString modelText = role.modelLabel.isEmpty() ? role.modelId : role.modelLabel;
            if (role.id == QStringLiteral("pm") && modelText.isEmpty())
                modelText = QStringLiteral("Inherit");
            const QString state = runner_ ? runner_->roleState(role.id) : QStringLiteral("idle");
            const QString stateDisplay = state.left(1).toUpper() + state.mid(1);
            const QString ticket = runner_ ? runner_->roleCurrentTicket(role.id) : QString();
            const TeamRoleUsage usage = runner_ ? runner_->roleUsage(role.id) : TeamRoleUsage{};
            const QString costText = usage.hasCost ? lazycoder::formatUsd(usage.cost)
                                                   : QStringLiteral("—");
            const QString ticketText = ticket.isEmpty() ? QStringLiteral("No ticket")
                                                        : QStringLiteral("Ticket ") + ticket;
            const QString text =
                QStringLiteral("%1\n%2 · %3\n%4\n%5 tok · %6")
                    .arg(role.name, modelText, stateDisplay, ticketText,
                         teamFormatTokensCompact(usage.totalTokens), costText);
            auto* chip = makeButton(text);
            chip->setObjectName(QStringLiteral("roleChip"));
            chip->setProperty("roleId", role.id);
            chip->setProperty("roleState", state);
            chip->setProperty("roleModel", modelText);
            chip->setProperty("currentTicket", ticket);
            chip->setProperty("roleTokens", usage.totalTokens);
            chip->setProperty("roleCost", usage.hasCost ? usage.cost : QVariant());
            chip->setMinimumHeight(84);
            chip->setToolTip(QStringLiteral("Open %1 chat · %2 · %3 · %4")
                                 .arg(role.name, modelText, stateDisplay, ticketText));
            rolesStrip_->addWidget(chip, 1);
            QObject::connect(chip, &QPushButton::clicked, this,
                             [this, id = role.id] { openRoleChat(id); });
        }
        rolesStrip_->addStretch(1);
    }

    const bool noProject = !runner_ || !runner_->hasProject();
    if (emptyState_) emptyState_->setVisible(noProject);
    if (boardContent_) boardContent_->setVisible(!noProject);
    if (noProject) {
        if (masterPrompt_) masterPrompt_->hide();
        if (boardTitle_) boardTitle_->setText(QStringLiteral("Team board"));
        if (headerFolder_) headerFolder_->clear();
        if (headerState_) headerState_->clear();
        if (progress_) progress_->setText(QString());
        if (iterationLabel_) iterationLabel_->clear();
        if (spendLabel_) spendLabel_->clear();
        if (reasonLabel_) reasonLabel_->clear();
        if (resumeStopBtn_) resumeStopBtn_->hide();
        if (raiseLimitBtn_) raiseLimitBtn_->hide();
        if (checksFeed_) checksFeed_->clear();
        if (banner_) banner_->hide();
        if (pauseBtn_) pauseBtn_->setText(QStringLiteral("Pause"));
        if (detail_) detail_->hide();
        if (contextPanel_) contextPanel_->hide();
        if (reportLabel_) reportLabel_->clear();
        refreshActivityFeed();
        refreshNetwork();
        return;
    }

    const TeamProject& project = runner_->project();
    if (boardTitle_) boardTitle_->setText(project.name);
    if (headerFolder_) headerFolder_->setText(project.folder);
    if (headerState_) headerState_->setText(stateText());
    if (masterPrompt_) {
        masterPrompt_->setVisible(!project.prompt.isEmpty());
        masterPrompt_->setText(project.prompt.isEmpty()
                                   ? QString()
                                   : QStringLiteral("Goal: ") + project.prompt);
        masterPrompt_->setToolTip(project.prompt);
    }

    static const QString names[4] = {QStringLiteral("Waiting"), QStringLiteral("Working"),
                                     QStringLiteral("Review"), QStringLiteral("Done")};
    int counts[4] = {0, 0, 0, 0};

    // Collect and detach existing cards so they can be reused by ticket id
    // and animated between columns instead of being destroyed/recreated.
    QHash<QString, TicketCard*> oldCards;
    QHash<QString, QPoint> oldCenters;
    for (TicketCard* card : findChildren<TicketCard*>()) {
        oldCards.insert(card->ticketId(), card);
        if (card->isVisible())
            oldCenters.insert(card->ticketId(), card->mapToGlobal(card->rect().center()));
        card->hide();
        card->setParent(nullptr);
    }
    for (auto* column : columns_) {
        while (QLayoutItem* item = column->takeAt(0)) {
            if (QWidget* w = item->widget()) {
                if (!qobject_cast<TicketCard*>(w)) w->deleteLater();
            }
            delete item;
        }
    }

    const auto roleNameFor = [this](const QString& id) {
        if (id == QStringLiteral("review")) return QStringLiteral("Review");
        if (runner_) {
            if (const Role* role = runner_->roleById(id)) return role->name;
        }
        for (const Role& role : roles_) if (role.id == id) return role.name;
        return id;
    };
    const auto columnFor = [](TicketStatus status) {
        switch (status) {
        case TicketStatus::Waiting: return 0;
        case TicketStatus::Working:
        case TicketStatus::Blocked:
        case TicketStatus::Failed: return 1;
        case TicketStatus::Review: return 2;
        case TicketStatus::Done: return 3;
        }
        return 0;
    };
    const auto statusText = [](TicketStatus status) {
        switch (status) {
        case TicketStatus::Waiting: return QStringLiteral("Waiting");
        case TicketStatus::Working: return QStringLiteral("Working");
        case TicketStatus::Review: return QStringLiteral("Review");
        case TicketStatus::Done: return QStringLiteral("Done");
        case TicketStatus::Blocked: return QStringLiteral("Blocked");
        case TicketStatus::Failed: return QStringLiteral("Failed");
        }
        return QStringLiteral("Waiting");
    };

    const QVector<Ticket>& tickets = runner_->tickets();
    QVector<QPointer<TicketCard>> pendingCards;
    for (const Ticket& ticket : tickets) {
        const int c = columnFor(ticket.status);
        ++counts[c];
        Ticket display = ticket;
        if (!display.waitingOn.isEmpty()) display.waitingOn = roleNameFor(display.waitingOn);
        TicketCard* card = oldCards.take(ticket.id);
        if (!card) {
            card = new TicketCard(display);
            card->setProperty("ticketStatusLabel", statusText(ticket.status));
        } else {
            card->setTicket(display);
            card->setProperty("ticketStatusLabel", statusText(ticket.status));
        }
        card->onClick = [this, id = ticket.id] { selectTicket(id); };
        card->onRetry = [this, id = ticket.id] {
            if (runner_) runner_->retryTicket(id);
        };
        columns_[c]->addWidget(card);
        card->show();
        pendingCards.append(card);
    }
    for (TicketCard* stale : oldCards) stale->deleteLater();

    for (int c = 0; c < 4; ++c) {
        columns_[c]->addStretch();
        columnTitles_[c]->setText(QStringLiteral("%1  %2").arg(names[c]).arg(counts[c]));
    }

    // Slide + fade cards that moved columns (or appear for the first time):
    // 200 ms OutCubic, skipped when UI animations are disabled.
    if (!pendingCards.isEmpty()) {
        QTimer::singleShot(0, this, [pendingCards, oldCenters]() {
            if (!lazycoder::uiAnimationsEnabled()) return;
            for (const QPointer<TicketCard>& ptr : pendingCards) {
                TicketCard* card = ptr.data();
                if (!card || !card->isVisible()) continue;
                auto* effect = new QGraphicsOpacityEffect(card);
                card->setGraphicsEffect(effect);
                effect->setOpacity(0.0);
                auto* fade = new QPropertyAnimation(effect, "opacity", card);
                fade->setDuration(200);
                fade->setStartValue(0.0);
                fade->setEndValue(1.0);
                fade->setEasingCurve(QEasingCurve::OutCubic);
                fade->start(QAbstractAnimation::DeleteWhenStopped);
                const QPoint targetGlobal = card->mapToGlobal(card->rect().center());
                if (oldCenters.contains(card->ticketId())) {
                    const QPoint oldCenter = oldCenters.value(card->ticketId());
                    if ((oldCenter - targetGlobal).manhattanLength() > 4) {
                        const QRect target = card->geometry();
                        card->setGeometry(target.translated(oldCenter - targetGlobal));
                        auto* slide = new QPropertyAnimation(card, "geometry", card);
                        slide->setDuration(200);
                        slide->setStartValue(target.translated(oldCenter - targetGlobal));
                        slide->setEndValue(target);
                        slide->setEasingCurve(QEasingCurve::OutCubic);
                        slide->start(QAbstractAnimation::DeleteWhenStopped);
                    }
                }
                card->setProperty("cardAnimated", true);
            }
        });
    }

    if (pmChip_ && runner_) pmChip_->setVisible(runner_->roleRunning(QStringLiteral("pm")));
    if (progress_)
        progress_->setText(runner_->planning() && tickets.isEmpty()
                               ? QStringLiteral("Planning…")
                               : QStringLiteral("%1 of %2 done").arg(counts[3]).arg(tickets.size()));
    if (pauseBtn_) pauseBtn_->setText(runner_->paused() ? QStringLiteral("Resume") : QStringLiteral("Pause"));
    if (iterationLabel_) {
        iterationLabel_->setText(runner_->maxIterations() > 0
                                     ? QStringLiteral("Iteration %1 of %2")
                                           .arg(runner_->iteration()).arg(runner_->maxIterations())
                                     : QStringLiteral("Iteration %1 (unlimited)").arg(runner_->iteration()));
    }
    if (spendLabel_) {
        const double spend = runner_->totalCostUsd();
        spendLabel_->setText(runner_->costCapUsd() > 0
                                 ? QStringLiteral("Spend $%1 / $%2").arg(spend, 0, 'f', 4).arg(runner_->costCapUsd(), 0, 'f', 4)
                                 : QStringLiteral("Spend $%1 · cap unlimited").arg(spend, 0, 'f', 4));
    }
    if (checksFeed_) {
        const QStringList checks = !project.lockedChecks.isEmpty() ? project.lockedChecks : project.acceptanceChecks;
        QStringList lines;
        if (!checks.isEmpty()) {
            for (const QString& c : checks) lines.append(QStringLiteral("LOCKED: ") + c);
        }
        lines.append(project.checkResults.isEmpty() ? QStringLiteral("No acceptance checks run yet.")
                                                    : project.checkResults.join(QStringLiteral("\n")));
        checksFeed_->setPlainText(lines.join(QStringLiteral("\n")));
    }
    const QString reason = !project.stopReason.isEmpty()
        ? QStringLiteral("Stopped: ") + project.stopReason
        : (!project.waitingReason.isEmpty()
               ? QStringLiteral("Waiting: ") + project.waitingReason
               : QString());
    if (masterPrompt_) {
        if (reason.isEmpty()) masterPrompt_->setText(project.prompt.isEmpty() ? QString() : QStringLiteral("Goal: ") + project.prompt);
        else masterPrompt_->setText(QStringLiteral("Goal: %1\n%2").arg(project.prompt, reason));
    }
    if (resumeStopBtn_) {
        resumeStopBtn_->setVisible(!project.stopReason.isEmpty());
        raiseLimitBtn_->setVisible(project.stopReason.contains(QStringLiteral("iterations"), Qt::CaseInsensitive)
                                   || project.stopReason.contains(QStringLiteral("Cost cap"), Qt::CaseInsensitive)
                                   || project.stopReason.contains(QStringLiteral("Time cap"), Qt::CaseInsensitive)
                                   || project.stopReason.contains(QStringLiteral("improvement"), Qt::CaseInsensitive));
    }
    refreshActivityFeed();
    refreshNetwork();

    const bool planning = runner_->planning();
    const bool runningStage = runner_->stage() == 1 && !runner_->paused();
    const bool showBanner = planning || runner_->paused() || runner_->stage() == 0 || runningStage;
    if (banner_) banner_->setVisible(showBanner);
    if (showBanner) {
        bannerMain_->show();
        if (planning) {
            bannerText_->setText(QStringLiteral("Tech lead is planning… tickets will appear here as soon as the plan lands."));
            bannerAlt_->hide();
            bannerMain_->show();
            bannerMain_->setEnabled(false);
            bannerMain_->setText(QStringLiteral("Planning…"));
        } else if (runningStage) {
            QString runningText = QStringLiteral("Team is running.");
            for (const Ticket& ticket : tickets) {
                if (ticket.status == TicketStatus::Working) {
                    runningText = QStringLiteral("Running: %1 %2 — %3. Open a role chat to watch or interrupt.")
                                      .arg(ticket.id, ticket.title, ticket.owner);
                    break;
                }
                if (ticket.status == TicketStatus::Blocked || ticket.status == TicketStatus::Failed) {
                    runningText = QStringLiteral("%1 %2 — %3 (retry when ready).")
                                      .arg(ticket.id, ticket.title,
                                           ticket.blockedReason.isEmpty() ? ticket.activity : ticket.blockedReason);
                }
                if (ticket.status == TicketStatus::Review && ticket.activity.contains(QStringLiteral("review"), Qt::CaseInsensitive)) {
                    runningText = QStringLiteral("Reviewing: %1 %2 — %3.").arg(ticket.id, ticket.title, ticket.activity);
                    break;
                }
            }
            bannerText_->setText(runningText);
            bannerAlt_->hide();
            bannerMain_->hide();
        } else if (runner_->paused()) {
            bannerText_->setText(QStringLiteral("Team paused. Resume when ready — queued instructions stay queued."));
            bannerAlt_->hide();
            bannerMain_->setEnabled(true);
            bannerMain_->setText(QStringLiteral("Resume"));
        } else if (tickets.isEmpty()) {
            bannerText_->setText(QStringLiteral("No tickets yet — make a plan with the tech lead."));
            bannerAlt_->show();
            bannerAlt_->setText(QStringLiteral("Edit project"));
            bannerMain_->setEnabled(true);
            bannerMain_->setText(QStringLiteral("Make plan"));
        } else {
            bannerText_->setText(QStringLiteral("Plan ready. Check the tickets, then approve."));
            bannerAlt_->show();
            bannerAlt_->setText(QStringLiteral("Edit project"));
            bannerMain_->setEnabled(true);
            bannerMain_->setText(QStringLiteral("Approve and start"));
        }
    }

    if (detail_ && detail_->isVisible()) {
        if (!selectedTicketId_.isEmpty()) {
            for (int i = 0; i < tickets.size(); ++i) {
                if (tickets.at(i).id == selectedTicketId_) {
                    showDetail(i);
                    return;
                }
            }
            detail_->hide();
            selected_ = -1;
            selectedTicketId_.clear();
        } else if (selected_ >= 0 && selected_ < tickets.size()) {
            showDetail(selected_);
        }
    }
}

void TeamPage::showDetail(int index) {
    if (!runner_ || index < 0 || index >= runner_->tickets().size()) return;
    selected_ = index;
    const Ticket& t = runner_->tickets().at(index);
    selectedTicketId_ = t.id;
    QString status = QStringLiteral("Waiting");
    switch (t.status) {
    case TicketStatus::Waiting: status = QStringLiteral("Waiting"); break;
    case TicketStatus::Working: status = QStringLiteral("Working"); break;
    case TicketStatus::Review: status = QStringLiteral("Review"); break;
    case TicketStatus::Done: status = QStringLiteral("Done"); break;
    case TicketStatus::Blocked: status = QStringLiteral("Blocked"); break;
    case TicketStatus::Failed: status = QStringLiteral("Failed"); break;
    }
    detailTitle_->setText(t.id + QStringLiteral("  ") + t.title);
    detailMeta_->setText(QStringLiteral("%1 · %2 · Attempts: %3")
                             .arg(t.owner, status).arg(qMax(0, t.attempts)));
    detailGoal_->setText(QStringLiteral("Goal: ") + (t.goal.isEmpty() ? t.title : t.goal));
    detailCheck_->setText(QStringLiteral("Check: %1 [%2]%3")
                              .arg(t.check.isEmpty() ? QStringLiteral("none") : t.check,
                                   t.checkPassed ? QStringLiteral("PASS") : QStringLiteral("FAIL"),
                                   t.checkOutput.isEmpty() ? QString() : QStringLiteral("\n") + t.checkOutput));
    detailMeta_->setText(QStringLiteral("%1 · %2 · Attempts: %3 · Nudges: %4")
                             .arg(t.owner, status).arg(qMax(0, t.attempts)).arg(qMax(0, t.nudges)));
    detailActivity_->setText(QStringLiteral("Activity: ")
                             + (t.activity.isEmpty() ? QStringLiteral("—") : t.activity)
                             + (t.blockedReason.isEmpty() ? QString()
                                                          : QStringLiteral(" — ") + t.blockedReason));
    QString feedback = t.feedback.trimmed();
    if (!t.blockedReason.isEmpty() && t.status == TicketStatus::Blocked)
        feedback = feedback.isEmpty() ? t.blockedReason
                                      : feedback + QStringLiteral("\n") + t.blockedReason;
    detailFeedback_->setText(QStringLiteral("Review feedback: ")
                             + (feedback.isEmpty() ? QStringLiteral("none") : feedback));
    detailDiff_->setPlainText(t.diff.isEmpty() ? QStringLiteral("No changes yet") : t.diff);
    if (detailRetry_)
        detailRetry_->setVisible(t.status == TicketStatus::Blocked || t.status == TicketStatus::Failed);
    detail_->show();
}

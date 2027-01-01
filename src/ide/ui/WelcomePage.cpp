#include "ide/ui/WelcomePage.h"
#include "core/theme.h"
#include "ide/ui/Icons.h"
#include "ide/ui/ThemeManager.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QVBoxLayout>

WelcomePage::WelcomePage(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("ideWelcome"));
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(24, 24, 24, 24);
    outer->addStretch(1);

    auto *column = new QVBoxLayout();
    column->setSpacing(12);
    column->setAlignment(Qt::AlignHCenter);

    auto *icon = new QLabel(this);
    icon->setObjectName(QStringLiteral("welcomeFolderIcon"));
    icon->setAlignment(Qt::AlignHCenter);
    icon->setPixmap(iconFor(QStringLiteral("folder")).pixmap(56, 56));
    column->addWidget(icon);

    auto *title = new QLabel(QStringLiteral("Open a Folder"), this);
    title->setObjectName(QStringLiteral("welcomeTitle"));
    title->setAlignment(Qt::AlignHCenter);
    title->setFont(lazycoder::displayFont(24, QFont::Medium));
    column->addWidget(title);

    auto *sub = new QLabel(
        QStringLiteral("Open a project folder to start editing, browsing files, and using the built-in AI chat."),
        this);
    sub->setObjectName(QStringLiteral("welcomeSub"));
    sub->setAlignment(Qt::AlignHCenter);
    sub->setWordWrap(true);
    sub->setMaximumWidth(460);
    column->addWidget(sub, 0, Qt::AlignHCenter);

    auto *open = new QPushButton(QStringLiteral("  Open Folder…"), this);
    open->setObjectName(QStringLiteral("welcomeOpenFolderButton"));
    open->setIcon(iconFor(QStringLiteral("folder")));
    open->setCursor(Qt::PointingHandCursor);
    open->setMinimumHeight(38);
    open->setMinimumWidth(180);
    column->addWidget(open, 0, Qt::AlignHCenter);

    auto *palette = new QPushButton(QStringLiteral("  Command Palette"), this);
    palette->setObjectName(QStringLiteral("welcomeCommandPaletteButton"));
    palette->setIcon(iconFor(QStringLiteral("search")));
    palette->setCursor(Qt::PointingHandCursor);
    palette->setMinimumHeight(34);
    column->addWidget(palette, 0, Qt::AlignHCenter);

    auto *recentTitle = new QLabel(QStringLiteral("RECENT"), this);
    recentTitle->setObjectName(QStringLiteral("ideSectionTitle"));
    recentTitle->setAlignment(Qt::AlignHCenter);
    recentTitle->setStyleSheet(QStringLiteral("color: %1; font-size: 11px; font-weight: 700; letter-spacing: 0.8px; margin-top: 14px;")
                                   .arg(ThemeManager::instance().color(ThemeKeys::sectionHeader).name()));
    column->addWidget(recentTitle);

    m_recentBox = new QVBoxLayout();
    m_recentBox->setSpacing(4);
    column->addLayout(m_recentBox);

    outer->addLayout(column);
    outer->addStretch(1);

    connect(open, &QPushButton::clicked, this, &WelcomePage::openFolderRequested);
    connect(palette, &QPushButton::clicked, this, &WelcomePage::openPaletteRequested);
}

void WelcomePage::setRecent(const QStringList &folders) {
    QLayoutItem *child = nullptr;
    while ((child = m_recentBox->takeAt(0)) != nullptr) {
        delete child->widget();
        delete child;
    }
    const ThemeManager &tm = ThemeManager::instance();
    const QString accent = tm.cssColor(ThemeKeys::accent);
    const QString hover = tm.cssColor(ThemeKeys::menuHover);
    const QString text = tm.cssColor(ThemeKeys::text);
    const QString border = tm.cssColor(ThemeKeys::border);
    for (const QString &f : folders) {
        if (f.trimmed().isEmpty()) continue;
        auto *b = new QPushButton(f, this);
        b->setObjectName(QStringLiteral("welcomeRecentButton"));
        b->setIcon(iconFor(QStringLiteral("folder")));
        b->setFlat(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setMaximumWidth(460);
        b->setStyleSheet(QStringLiteral(
            "QPushButton { text-align: left; color: %1; padding: 6px 10px; border: 1px solid transparent; border-radius: 6px; background: transparent; font-size: 12px; }"
            "QPushButton:hover { background: %2; color: %3; border-color: %4; }")
            .arg(accent, hover, text, border));
        connect(b, &QPushButton::clicked, this, [this, f] { emit openRecentRequested(f); });
        m_recentBox->addWidget(b, 0, Qt::AlignHCenter);
    }
}

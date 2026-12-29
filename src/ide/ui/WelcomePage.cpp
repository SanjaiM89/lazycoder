#include "ide/ui/WelcomePage.h"
#include "ide/ui/Icons.h"
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QVBoxLayout>

WelcomePage::WelcomePage(QWidget *parent) : QWidget(parent) {
    auto *outer = new QHBoxLayout(this);
    outer->addStretch(1);

    auto *col = new QVBoxLayout();
    col->setSpacing(16);
    col->setContentsMargins(20, 40, 20, 40);

    // Hero logo + title
    const QPixmap brandPm(QStringLiteral(":/app/logo.png"));
    if (!brandPm.isNull()) {
        auto *brand = new QLabel(this);
        brand->setPixmap(brandPm.scaled(76, 76, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        brand->setAlignment(Qt::AlignHCenter);
        col->addWidget(brand);
    }
    auto *title = new QLabel(QStringLiteral("Viginity"), this);
    title->setObjectName(QStringLiteral("welcomeTitle"));
    title->setAlignment(Qt::AlignHCenter);
    col->addWidget(title);

    auto *sub = new QLabel(QStringLiteral("Fast, Qt6-native IDE with built-in agentic intelligence"), this);
    sub->setObjectName(QStringLiteral("welcomeSub"));
    sub->setAlignment(Qt::AlignHCenter);
    col->addWidget(sub);

    // Action cards / buttons
    auto *actionRow = new QHBoxLayout();
    actionRow->setSpacing(12);
    auto *open = new QPushButton(QStringLiteral("  Open Folder…"), this);
    open->setIcon(iconFor(QStringLiteral("folder")));
    open->setCursor(Qt::PointingHandCursor);
    open->setMinimumHeight(38);

    auto *palette = new QPushButton(QStringLiteral("  Command Palette"), this);
    palette->setIcon(iconFor(QStringLiteral("search")));
    palette->setCursor(Qt::PointingHandCursor);
    palette->setMinimumHeight(38);

    actionRow->addWidget(open);
    actionRow->addWidget(palette);
    col->addLayout(actionRow);

    // Keyboard Shortcuts Table
    auto *grid = new QGridLayout();
    grid->setHorizontalSpacing(16);
    grid->setVerticalSpacing(8);
    grid->setContentsMargins(10, 10, 10, 10);

    const char *keys[] = {"Ctrl+P", "Ctrl+Shift+P", "Ctrl+Shift+O", "Ctrl+`", "F12", "Ctrl+S"};
    const char *acts[] = {"Quick Open file", "Command Palette", "File Symbols", "Toggle Terminal", "Go to definition", "Save File"};
    for (int i = 0; i < 6; ++i) {
        auto *k = new QLabel(QString::fromUtf8(keys[i]), this);
        k->setObjectName(QStringLiteral("shortcutKey"));
        k->setAlignment(Qt::AlignCenter);

        auto *a = new QLabel(QString::fromUtf8(acts[i]), this);
        a->setStyleSheet(QStringLiteral("color: #a1a1aa; font-size: 12px;"));

        grid->addWidget(k, i / 2, (i % 2) * 2, Qt::AlignRight);
        grid->addWidget(a, i / 2, (i % 2) * 2 + 1, Qt::AlignLeft);
    }
    col->addLayout(grid);

    // Recent Folders section
    auto *recentTitle = new QLabel(QStringLiteral("RECENT WORKSPACES"), this);
    recentTitle->setStyleSheet(QStringLiteral("color: #71717a; font-size: 11px; font-weight: 700; letter-spacing: 0.8px; margin-top: 10px;"));
    col->addWidget(recentTitle);

    m_recentBox = new QVBoxLayout();
    m_recentBox->setSpacing(4);
    col->addLayout(m_recentBox);

    outer->addLayout(col, 2);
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
    for (const QString &f : folders) {
        auto *b = new QPushButton(f, this);
        b->setIcon(iconFor(QStringLiteral("folder")));
        b->setFlat(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setStyleSheet(QStringLiteral(
            "QPushButton { text-align: left; color: #38bdf8; padding: 6px 10px; border-radius: 4px; background: transparent; font-size: 12px; }"
            "QPushButton:hover { background: #27272a; color: #ffffff; }"
        ));
        connect(b, &QPushButton::clicked, this, [this, f] { emit openRecentRequested(f); });
        m_recentBox->addWidget(b);
    }
}

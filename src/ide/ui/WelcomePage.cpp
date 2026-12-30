#include "ide/ui/WelcomePage.h"
#include "core/theme.h"
#include "ide/ui/Icons.h"
#include "ide/ui/ThemeManager.h"
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QVBoxLayout>

WelcomePage::WelcomePage(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("ideWelcome"));
    auto *outer = new QHBoxLayout(this);
    outer->addStretch(1);

    auto *col = new QVBoxLayout();
    col->setSpacing(16);
    col->setContentsMargins(20, 40, 20, 40);

    const QPixmap brandPm(QStringLiteral(":/resources/app.png"));
    if (!brandPm.isNull()) {
        auto *brand = new QLabel(this);
        brand->setPixmap(brandPm.scaled(72, 72, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        brand->setAlignment(Qt::AlignHCenter);
        col->addWidget(brand);
    }
    auto *title = new QLabel(QStringLiteral("LazyCoder IDE"), this);
    title->setObjectName(QStringLiteral("welcomeTitle"));
    title->setAlignment(Qt::AlignHCenter);
    title->setFont(lazycoder::displayFont(28, QFont::Medium));
    col->addWidget(title);

    auto *sub = new QLabel(QStringLiteral("Native editor workbench with LazyCoder themes, optional website sign-in and Zed binary extensions"), this);
    sub->setObjectName(QStringLiteral("welcomeSub"));
    sub->setAlignment(Qt::AlignHCenter);
    sub->setWordWrap(true);
    sub->setMaximumWidth(520);
    col->addWidget(sub, 0, Qt::AlignHCenter);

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

    auto *grid = new QGridLayout();
    grid->setHorizontalSpacing(16);
    grid->setVerticalSpacing(8);
    grid->setContentsMargins(10, 10, 10, 10);

    const char *keys[] = {"Ctrl+P", "Ctrl+Shift+P", "Ctrl+Shift+O", "Ctrl+`", "F12", "Ctrl+S", "Ctrl+Shift+F", "Ctrl+Shift+I"};
    const char *acts[] = {"Quick Open file", "Command Palette", "File Symbols", "Toggle Terminal", "Go to definition", "Save File", "Search in folder", "Back to LazyCoder"};
    const QColor keyFg = ThemeManager::instance().color(ThemeKeys::text);
    const QColor actFg = ThemeManager::instance().color(ThemeKeys::secondaryText);
    for (int i = 0; i < 8; ++i) {
        auto *k = new QLabel(QString::fromUtf8(keys[i]), this);
        k->setObjectName(QStringLiteral("shortcutKey"));
        k->setAlignment(Qt::AlignCenter);
        k->setFont(lazycoder::codeFont(11));
        k->setStyleSheet(QStringLiteral("color:%1; background:%2; border:1px solid %3; border-radius:5px; padding:2px 7px;")
                             .arg(keyFg.name(), ThemeManager::instance().color(ThemeKeys::inputBackground).name(),
                                  ThemeManager::instance().color(ThemeKeys::border).name()));

        auto *a = new QLabel(QString::fromUtf8(acts[i]), this);
        a->setStyleSheet(QStringLiteral("color: %1; font-size: 12px;").arg(actFg.name()));

        grid->addWidget(k, i / 2, (i % 2) * 2, Qt::AlignRight);
        grid->addWidget(a, i / 2, (i % 2) * 2 + 1, Qt::AlignLeft);
    }
    col->addLayout(grid);

    auto *recentTitle = new QLabel(QStringLiteral("RECENT WORKSPACES"), this);
    recentTitle->setObjectName(QStringLiteral("ideSectionTitle"));
    recentTitle->setStyleSheet(QStringLiteral("color: %1; font-size: 11px; font-weight: 700; letter-spacing: 0.8px; margin-top: 10px;")
                                   .arg(ThemeManager::instance().color(ThemeKeys::sectionHeader).name()));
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
    const QString accent = ThemeManager::instance().color(ThemeKeys::accent).name();
    const QString hover = ThemeManager::instance().color(ThemeKeys::menuHover).name();
    const QString text = ThemeManager::instance().color(ThemeKeys::text).name();
    for (const QString &f : folders) {
        auto *b = new QPushButton(f, this);
        b->setIcon(iconFor(QStringLiteral("folder")));
        b->setFlat(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setStyleSheet(QStringLiteral(
            "QPushButton { text-align: left; color: %1; padding: 6px 10px; border-radius: 6px; background: transparent; font-size: 12px; }"
            "QPushButton:hover { background: %2; color: %3; }")
            .arg(accent, hover, text));
        connect(b, &QPushButton::clicked, this, [this, f] { emit openRecentRequested(f); });
        m_recentBox->addWidget(b);
    }
}

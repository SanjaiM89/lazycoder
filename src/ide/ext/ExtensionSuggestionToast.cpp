#include "ide/ext/ExtensionSuggestionToast.h"

#include "ide/ext/ZedExtensionHost.h"
#include "ide/ui/Icons.h"

#include <QEvent>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QStyle>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

ExtensionSuggestionToast::ExtensionSuggestionToast(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("extensionSuggestionToast"));
    setAttribute(Qt::WA_StyledBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setFixedWidth(390);
    setMaximumWidth(420);

    auto *shadow = new QGraphicsDropShadowEffect(this);
    shadow->setBlurRadius(28);
    shadow->setOffset(0, 8);
    shadow->setColor(QColor(0, 0, 0, 110));
    setGraphicsEffect(shadow);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 14, 14, 14);
    outer->setSpacing(10);

    auto *header = new QHBoxLayout;
    header->setSpacing(10);
    m_icon = new QLabel(this);
    m_icon->setObjectName(QStringLiteral("extensionSuggestionIcon"));
    m_icon->setFixedSize(34, 34);
    m_icon->setAlignment(Qt::AlignCenter);
    m_icon->setPixmap(iconFor(QStringLiteral("extensions")).pixmap(18, 18));
    header->addWidget(m_icon, 0, Qt::AlignTop);

    auto *heading = new QVBoxLayout;
    heading->setSpacing(2);
    m_title = new QLabel(this);
    m_title->setObjectName(QStringLiteral("extensionSuggestionTitle"));
    m_title->setWordWrap(true);
    heading->addWidget(m_title);
    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("extensionSuggestionStatus"));
    m_status->setWordWrap(true);
    m_status->hide();
    heading->addWidget(m_status);
    header->addLayout(heading, 1);

    m_close = new QToolButton(this);
    m_close->setObjectName(QStringLiteral("extensionSuggestionClose"));
    m_close->setIcon(iconFor(QStringLiteral("close")));
    m_close->setIconSize(QSize(14, 14));
    m_close->setAutoRaise(true);
    m_close->setFixedSize(24, 24);
    m_close->setToolTip(QStringLiteral("Dismiss"));
    header->addWidget(m_close, 0, Qt::AlignTop);
    outer->addLayout(header);

    m_body = new QLabel(this);
    m_body->setObjectName(QStringLiteral("extensionSuggestionBody"));
    m_body->setWordWrap(true);
    outer->addWidget(m_body);

    m_progress = new QProgressBar(this);
    m_progress->setObjectName(QStringLiteral("extensionSuggestionProgress"));
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setFormat(QStringLiteral("%p%"));
    m_progress->setTextVisible(true);
    m_progress->setFixedHeight(18);
    m_progress->hide();
    outer->addWidget(m_progress);

    auto *actions = new QHBoxLayout;
    actions->setSpacing(8);
    actions->addStretch(1);
    m_dismiss = new QPushButton(QStringLiteral("Not now"), this);
    m_dismiss->setObjectName(QStringLiteral("extensionSuggestionDismiss"));
    m_install = new QPushButton(QStringLiteral("Install"), this);
    m_install->setObjectName(QStringLiteral("extensionSuggestionInstall"));
    m_install->setCursor(Qt::PointingHandCursor);
    actions->addWidget(m_dismiss);
    actions->addWidget(m_install);
    outer->addLayout(actions);

    m_autoDismiss = new QTimer(this);
    m_autoDismiss->setSingleShot(true);
    connect(m_autoDismiss, &QTimer::timeout, this, &ExtensionSuggestionToast::dismissAuto);
    m_successTimer = new QTimer(this);
    m_successTimer->setSingleShot(true);
    connect(m_successTimer, &QTimer::timeout, this, &ExtensionSuggestionToast::dismissAuto);

    connect(m_install, &QPushButton::clicked, this, [this] {
        if (m_id.isEmpty() || m_installing) return;
        m_installing = true;
        m_autoDismiss->stop();
        m_successTimer->stop();
        m_status->setProperty("error", false);
        m_status->style()->unpolish(m_status);
        m_status->style()->polish(m_status);
        m_status->setText(QStringLiteral("Starting download…"));
        m_status->show();
        m_progress->setRange(0, 100);
        m_progress->setValue(0);
        setProgressVisible(true);
        updateInstallButtons(true);
        emit installRequested(m_id);
    });
    connect(m_dismiss, &QPushButton::clicked, this, &ExtensionSuggestionToast::dismiss);
    connect(m_close, &QToolButton::clicked, this, &ExtensionSuggestionToast::dismiss);

    if (parent) parent->installEventFilter(this);
    hide();
}

void ExtensionSuggestionToast::setAutoDismissMs(int ms)
{
    m_autoDismissMs = qMax(50, ms);
}

void ExtensionSuggestionToast::stopTimers()
{
    m_autoDismiss->stop();
    m_successTimer->stop();
}

void ExtensionSuggestionToast::setProgressVisible(bool visible)
{
    m_progress->setVisible(visible);
}

void ExtensionSuggestionToast::updateInstallButtons(bool installing)
{
    m_install->setEnabled(!installing);
    m_install->setVisible(!installing);
    m_dismiss->setEnabled(!installing);
    m_dismiss->setVisible(!installing);
}

void ExtensionSuggestionToast::showSuggestion(const ExtensionCatalogEntry &entry)
{
    stopTimers();
    m_id = entry.id;
    m_name = entry.name;
    m_installing = false;
    m_icon->setPixmap(iconFor(QStringLiteral("extensions")).pixmap(18, 18));
    m_title->setText(QStringLiteral("Install %1 extension?").arg(entry.name));
    QString detail = entry.description;
    if (!entry.features.isEmpty()) {
        const QStringList features = entry.features.mid(0, 4);
        detail += QStringLiteral("\n") + features.join(QStringLiteral(" · "));
    }
    m_body->setText(detail);
    m_body->show();
    m_status->hide();
    m_progress->hide();
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    updateInstallButtons(false);
    m_install->setText(QStringLiteral("Install"));
    show();
    raise();
    adjustSize();
    reposition();
    QTimer::singleShot(0, this, [this] {
        if (!isHidden()) reposition();
    });
    if (m_autoDismissMs > 0) m_autoDismiss->start(m_autoDismissMs);
}

void ExtensionSuggestionToast::showProgress(const QString &id, int percent, const QString &stage)
{
    if (id != m_id || !m_installing) return;
    const int clamped = qBound(0, percent, 100);
    m_progress->setRange(0, 100);
    m_progress->setValue(clamped);
    const QString label = stage.isEmpty()
        ? QStringLiteral("%1%").arg(clamped)
        : QStringLiteral("%1 %2%").arg(stage).arg(clamped);
    m_status->setText(label);
    m_status->show();
    setProgressVisible(true);
    reposition();
}

void ExtensionSuggestionToast::showSuccess(const QString &id)
{
    if (id != m_id) return;
    m_installing = false;
    stopTimers();
    m_progress->setRange(0, 100);
    m_progress->setValue(100);
    setProgressVisible(true);
    m_status->setProperty("error", false);
    m_status->style()->unpolish(m_status);
    m_status->style()->polish(m_status);
    m_status->setText(QStringLiteral("Installed successfully"));
    m_status->show();
    m_title->setText(QStringLiteral("%1 installed").arg(m_name));
    m_body->hide();
    updateInstallButtons(true);
    m_install->hide();
    m_dismiss->hide();
    m_icon->setPixmap(iconFor(QStringLiteral("check")).pixmap(18, 18));
    adjustSize();
    reposition();
    m_successTimer->start(900);
}

void ExtensionSuggestionToast::showError(const QString &id, const QString &error)
{
    if (id != m_id) return;
    m_installing = false;
    m_status->setProperty("error", true);
    m_status->style()->unpolish(m_status);
    m_status->style()->polish(m_status);
    m_status->setText(error.isEmpty() ? QStringLiteral("Install failed") : error);
    m_status->show();
    m_progress->hide();
    updateInstallButtons(false);
    m_install->setText(QStringLiteral("Retry"));
    adjustSize();
    reposition();
    if (m_autoDismissMs > 0) m_autoDismiss->start(m_autoDismissMs);
}

void ExtensionSuggestionToast::dismiss()
{
    if (!isVisible()) return;
    const QString id = m_id;
    stopTimers();
    m_installing = false;
    hide();
    if (!id.isEmpty()) emit dismissed(id);
}

void ExtensionSuggestionToast::dismissAuto()
{
    if (!isVisible()) return;
    const QString id = m_id;
    stopTimers();
    m_installing = false;
    hide();
    if (!id.isEmpty()) emit autoDismissed(id);
}

void ExtensionSuggestionToast::reposition()
{
    QWidget *p = parentWidget();
    if (!p || p->width() <= 0 || p->height() <= 0) return;
    adjustSize();
    const int x = qMax(12, p->width() - width() - 20);
    const int y = qMax(12, p->height() - height() - 20);
    move(x, y);
    raise();
}

void ExtensionSuggestionToast::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    reposition();
    QTimer::singleShot(0, this, [this] {
        if (!isHidden()) reposition();
    });
}

bool ExtensionSuggestionToast::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && !isHidden()) {
        if (event->type() == QEvent::Show) {
            reposition();
            QTimer::singleShot(0, this, [this] {
                if (!isHidden()) reposition();
            });
        } else if (event->type() == QEvent::Resize) {
            reposition();
        }
    }
    return QWidget::eventFilter(watched, event);
}

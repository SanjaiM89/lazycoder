#include "ide/ui/OutputPanel.h"

#include "core/theme.h"
#include "ide/ui/Icons.h"
#include "ide/ui/ThemeManager.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
constexpr qint64 kMaxChannelBytes = 512 * 1024;
}

OutputPanel::OutputPanel(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("outputPanel"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *toolbar = new QWidget(this);
    toolbar->setObjectName(QStringLiteral("outputToolbar"));
    auto *hl = new QHBoxLayout(toolbar);
    hl->setContentsMargins(8, 4, 8, 4);
    hl->setSpacing(6);

    m_picker = new QComboBox(toolbar);
    m_picker->setObjectName(QStringLiteral("outputChannelPicker"));
    m_picker->setMinimumWidth(140);
    m_picker->setMaximumWidth(220);
    m_picker->setCursor(Qt::PointingHandCursor);
    hl->addWidget(m_picker);

    m_status = new QLabel(toolbar);
    m_status->setObjectName(QStringLiteral("outputStatusLabel"));
    m_status->setFont(lazycoder::uiFont(10));
    hl->addWidget(m_status);

    hl->addStretch(1);

    auto makeBtn = [&](const QString &icon, const QString &tip, bool checkable = false) {
        auto *b = new QToolButton(toolbar);
        b->setObjectName(QStringLiteral("panelToolbarButton"));
        b->setIcon(iconFor(icon));
        b->setToolTip(tip);
        b->setCheckable(checkable);
        b->setCursor(Qt::PointingHandCursor);
        b->setAutoRaise(true);
        hl->addWidget(b);
        return b;
    };

    m_scrollBtn = makeBtn(QStringLiteral("chevron-down"), QStringLiteral("Auto-scroll to end"), true);
    m_scrollBtn->setChecked(true);
    m_wrapBtn = new QToolButton(toolbar);
    m_wrapBtn->setObjectName(QStringLiteral("panelToolbarButton"));
    m_wrapBtn->setText(QStringLiteral("Wrap"));
    m_wrapBtn->setToolTip(QStringLiteral("Toggle word wrap"));
    m_wrapBtn->setCheckable(true);
    m_wrapBtn->setCursor(Qt::PointingHandCursor);
    m_wrapBtn->setAutoRaise(true);
    hl->addWidget(m_wrapBtn);
    auto *copyBtn = makeBtn(QStringLiteral("copy"), QStringLiteral("Copy output"));
    auto *clearBtn = makeBtn(QStringLiteral("trash"), QStringLiteral("Clear output"));

    root->addWidget(toolbar);

    m_view = new QPlainTextEdit(this);
    m_view->setObjectName(QStringLiteral("outputView"));
    m_view->setReadOnly(true);
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_view->setMaximumBlockCount(10000);
    m_view->setFont(lazycoder::codeFont(10));
    root->addWidget(m_view, 1);

    // Default to the clean "Run" channel so background LSP notices don't take over Output.
    showChannel(QStringLiteral("Run"));

    auto applyStyle = [this, toolbar] {
        const ThemeManager &t = ThemeManager::instance();
        toolbar->setStyleSheet(QStringLiteral(
            "QWidget#outputToolbar { background:%1; border-bottom:1px solid %2; }")
            .arg(t.cssColor(ThemeKeys::sidebarBackground), t.cssColor(ThemeKeys::divider)));
        m_view->setStyleSheet(QStringLiteral(
            "QPlainTextEdit#outputView { background:%1; color:%2; border:none; padding:6px 10px;"
            " selection-background-color:%3; }")
            .arg(t.cssColor(ThemeKeys::editorBackground),
                 t.cssColor(ThemeKeys::editorForeground),
                 t.cssColor(ThemeKeys::selection)));
        m_status->setStyleSheet(QStringLiteral("color:%1; background:transparent;")
                                    .arg(t.cssColor(ThemeKeys::secondaryText)));
    };
    applyStyle();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [applyStyle](const QString &) { applyStyle(); });

    connect(m_picker, &QComboBox::currentTextChanged, this, [this](const QString &) {
        renderCurrentChannel();
    });
    connect(m_scrollBtn, &QToolButton::toggled, this, [this](bool on) { m_autoScroll = on; });
    connect(m_wrapBtn, &QToolButton::toggled, this, [this](bool on) {
        m_view->setLineWrapMode(on ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    });
    connect(copyBtn, &QToolButton::clicked, this, [this] {
        QApplication::clipboard()->setText(m_view->toPlainText());
    });
    connect(clearBtn, &QToolButton::clicked, this, [this] {
        clearChannel(currentChannel());
    });
}

QString OutputPanel::currentChannel() const
{
    return m_picker ? m_picker->currentText() : QString();
}

QString OutputPanel::channelText(const QString &channel) const
{
    QString out;
    for (const Entry &e : m_data.value(channel)) out += e.text;
    return out;
}

void OutputPanel::setRunningStatus(bool running, const QString &label)
{
    if (!m_status) return;
    if (running) {
        m_status->setText(label.isEmpty() ? QStringLiteral("Running…") : label);
    } else {
        m_status->setText(label);
    }
}

void OutputPanel::showChannel(const QString &name)
{
    if (name.isEmpty()) return;
    if (!m_data.contains(name)) {
        m_data.insert(name, {});
        m_sizes.insert(name, 0);
        m_picker->addItem(name);
    }
    if (m_picker->currentText() != name) m_picker->setCurrentText(name);
}

void OutputPanel::append(const QString &channel, const QString &text)
{
    appendInternal(channel, text, false);
}

void OutputPanel::appendError(const QString &channel, const QString &text)
{
    appendInternal(channel, text, true);
}

void OutputPanel::appendInternal(const QString &channel, const QString &text, bool isError)
{
    if (channel.isEmpty() || text.isEmpty()) return;
    if (!m_data.contains(channel)) {
        m_data.insert(channel, {});
        m_sizes.insert(channel, 0);
        m_picker->addItem(channel);
    }
    if (m_picker->currentText().isEmpty()) m_picker->setCurrentText(channel);

    const QString chunk = text.endsWith(QLatin1Char('\n')) ? text : text + QLatin1Char('\n');
    auto &entries = m_data[channel];
    entries.append(Entry{chunk, isError});
    qint64 &total = m_sizes[channel];
    total += chunk.size();
    while (total > kMaxChannelBytes && entries.size() > 1) {
        total -= entries.first().text.size();
        entries.removeFirst();
    }

    if (m_picker->currentText() == channel) {
        QTextCursor cursor = m_view->textCursor();
        cursor.movePosition(QTextCursor::End);
        QTextCharFormat fmt;
        fmt.setForeground(isError ? ThemeManager::instance().color(ThemeKeys::error)
                                  : ThemeManager::instance().color(ThemeKeys::editorForeground));
        cursor.insertText(chunk, fmt);
        if (m_autoScroll) {
            if (QScrollBar *sb = m_view->verticalScrollBar()) sb->setValue(sb->maximum());
        }
    }
}

void OutputPanel::clearChannel(const QString &channel)
{
    if (!m_data.contains(channel)) return;
    m_data[channel].clear();
    m_sizes[channel] = 0;
    if (m_picker->currentText() == channel) m_view->clear();
}

void OutputPanel::clearAll()
{
    for (auto it = m_data.begin(); it != m_data.end(); ++it) it.value().clear();
    for (auto it = m_sizes.begin(); it != m_sizes.end(); ++it) it.value() = 0;
    m_view->clear();
}

void OutputPanel::renderCurrentChannel()
{
    m_view->clear();
    const QString channel = currentChannel();
    if (!m_data.contains(channel)) return;
    const QColor normal = ThemeManager::instance().color(ThemeKeys::editorForeground);
    const QColor errCol = ThemeManager::instance().color(ThemeKeys::error);
    QTextCursor cursor = m_view->textCursor();
    for (const Entry &e : m_data.value(channel)) {
        QTextCharFormat fmt;
        fmt.setForeground(e.isError ? errCol : normal);
        cursor.insertText(e.text, fmt);
    }
    if (m_autoScroll) {
        if (QScrollBar *sb = m_view->verticalScrollBar()) sb->setValue(sb->maximum());
    }
}

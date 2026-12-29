#include "ide/ui/OutputPanel.h"
#include <QComboBox>
#include <QPlainTextEdit>
#include <QVBoxLayout>

OutputPanel::OutputPanel(QWidget *parent) : QWidget(parent) {
    auto *l = new QVBoxLayout(this);
    m_picker = new QComboBox(this);
    m_view = new QPlainTextEdit(this);
    m_view->setReadOnly(true);
    l->addWidget(m_picker);
    l->addWidget(m_view);
    connect(m_picker, &QComboBox::currentTextChanged, this, [this](const QString &name) {
        m_view->setPlainText(m_data.value(name));
    });
}

void OutputPanel::showChannel(const QString &name) {
    if (!m_data.contains(name)) {
        m_data.insert(name, {});
        m_picker->addItem(name);
    }
    m_picker->setCurrentText(name);
}

void OutputPanel::append(const QString &channel, const QString &text) {
    showChannel(channel);
    m_data[channel] += text + (text.endsWith(QLatin1Char('\n')) ? QString() : QStringLiteral("\n"));
    if (m_picker->currentText() == channel) m_view->setPlainText(m_data[channel]);
}

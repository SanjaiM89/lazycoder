#include "ui/terminalpanel.h"

#include "ui/icons.h"
#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"
#include "ui/widgets.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTimer>
#include <QTextCursor>
#include <QVBoxLayout>

namespace lazycoder {

namespace {

// terminal-panel.js clean(): strip ANSI escapes (keeping any partial escape
// at the chunk tail for the next read), then normalize line endings.
QString stripAnsi(QString text, QString &pending)
{
  text = pending + text;
  pending.clear();
  QString out;
  out.reserve(text.size());

  int i = 0;
  const int n = int(text.size());
  while (i < n) {
    const QChar ch = text[i];
    if (ch == QChar(0x1b) || ch == QChar(0x9b)) {
      if (i + 1 >= n) {
        pending = text.mid(i);
        break;
      }
      const QChar next = text[i + 1];
      if (next == QLatin1Char('[') || ch == QChar(0x9b)) {
        // CSI: parameters/intermediates until a final byte.
        int j = i + (next == QLatin1Char('[') ? 2 : 1);
        bool closed = false;
        while (j < n) {
          const ushort u = text[j].unicode();
          ++j;
          if (u >= 0x40 && u <= 0x7e) {
            closed = true;
            break;
          }
        }
        if (!closed) {
          pending = text.mid(i);
          break;
        }
        i = j;
        continue;
      }
      if (next == QLatin1Char(']')) {
        // OSC: until BEL or ESC backslash.
        int j = i + 2;
        bool closed = false;
        while (j < n) {
          if (text[j] == QChar(0x07)) {
            closed = true;
            ++j;
            break;
          }
          if (text[j] == QChar(0x1b) && j + 1 < n && text[j + 1] == QLatin1Char('\\')) {
            closed = true;
            j += 2;
            break;
          }
          ++j;
        }
        if (!closed) {
          pending = text.mid(i);
          break;
        }
        i = j;
        continue;
      }
      // Two/three-byte escapes (charset selection etc.): skip ESC + intermediates + final.
      int j = i + 1;
      while (j < n && text[j].unicode() >= 0x20 && text[j].unicode() <= 0x2f) ++j;
      if (j >= n) {
        pending = text.mid(i);
        break;
      }
      i = j + 1;
      continue;
    }
    out += ch;
    ++i;
  }

  // A program emitting ESC[ + endless parameter bytes (never a final
  // byte) must not grow the retained pending escape without bound.
  if (pending.size() > 4096) pending.clear();
  out.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  out.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  return out;
}

} // namespace

TerminalPanel::TerminalPanel(QWidget *parent) : QWidget(parent)
{
  setFixedHeight(276); // .terminal-panel height, positioned by the window
  repaintOnThemeChange(this);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  auto *head = new QWidget(this);
  head->setFixedHeight(32);
  auto *headLayout = new QHBoxLayout(head);
  headLayout->setContentsMargins(10, 0, 6, 0);
  headLayout->setSpacing(6);
  statusDot_ = new QLabel(QStringLiteral("●"), head);
  statusDot_->setFont(uiFont(10));
  statusDot_->setFixedSize(12, 12);
  statusDot_->setAlignment(Qt::AlignCenter);
  setStatusRunning(false);
  headLayout->addWidget(statusDot_, 0, Qt::AlignVCenter);
  auto *glyph = new QLabel(head);
  glyph->setPixmap(iconPixmap(QStringLiteral("terminal"), 13, theme().textSecondary));
  headLayout->addWidget(glyph);
  auto *title = new QLabel(QStringLiteral("Terminal"), head);
  title->setFont(uiFont(11, QFont::DemiBold));
  QPalette titlePalette;
  titlePalette.setColor(QPalette::WindowText, theme().textSecondary);
  title->setPalette(titlePalette);
  headLayout->addWidget(title);
  cwd_ = new QLabel(head);
  cwd_->setFont(codeFont(9.5));
  QPalette cwdPalette;
  cwdPalette.setColor(QPalette::WindowText, theme().textMuted);
  cwd_->setPalette(cwdPalette);
  headLayout->addWidget(cwd_, 1);
  auto *restart = new IconButton(QStringLiteral("refresh"), 12, head);
  restart->setFixedSize(24, 24);
  restart->setRadius(6);
  restart->setToolTip(QStringLiteral("Restart"));
  connect(restart, &QAbstractButton::clicked, this, [this] {
    if (process_) {
      QProcess *old = process_;
      process_ = nullptr;
      old->disconnect(this);
      old->closeWriteChannel();
      old->terminate();
      QTimer::singleShot(800, old, [old] {
        if (old->state() != QProcess::NotRunning) old->kill();
        old->deleteLater();
      });
    }
    stopping_ = false;
    buffer_.clear();
    flushedChars_ = 0;
    pendingTrim_ = 0;
    pendingEscape_.clear();
    pendingBytes_.clear();
    if (output_) output_->clear();
    startSession();
  });
  headLayout->addWidget(restart);
  auto *close = new IconButton(QStringLiteral("close"), 12, head);
  close->setFixedSize(24, 24);
  close->setRadius(6);
  close->setToolTip(QStringLiteral("Close"));
  connect(close, &QAbstractButton::clicked, this, [this] { emit closeRequested(); });
  headLayout->addWidget(close);
  layout->addWidget(head);

  auto *headSep = new QFrame(this);
  headSep->setFrameShape(backdrop::active() ? QFrame::NoFrame : QFrame::HLine);
  headSep->setFixedHeight(1);
  if (!backdrop::active()) {
    QPalette sepPalette = headSep->palette();
    sepPalette.setColor(QPalette::Window, theme().borderTertiary);
    headSep->setPalette(sepPalette);
    headSep->setAutoFillBackground(true);
  }
  headSep->setVisible(!backdrop::active());
  layout->addWidget(headSep);

  output_ = new QPlainTextEdit(this);
  output_->setReadOnly(true);
  // Never take keyboard focus: clicks in the output must not steal the
  // command input's focus (typing there would silently go nowhere).
  output_->setFocusPolicy(Qt::NoFocus);
  output_->setFrameShape(QFrame::NoFrame);
  output_->setFont(codeFont(11));
  output_->setLineWrapMode(QPlainTextEdit::NoWrap);
  output_->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
  output_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  QPalette outputPalette = output_->palette();
  outputPalette.setColor(QPalette::Base, backdrop::active() ? QColor(Qt::transparent) : theme().bgContainer);
  outputPalette.setColor(QPalette::Text, theme().textSecondary);
  outputPalette.setColor(QPalette::Highlight, theme().selection);
  output_->setPalette(outputPalette);
  output_->installEventFilter(this);
  output_->viewport()->installEventFilter(this);
  layout->addWidget(output_, 1);

  auto *inputSep = new QFrame(this);
  inputSep->setFrameShape(backdrop::active() ? QFrame::NoFrame : QFrame::HLine);
  inputSep->setFixedHeight(1);
  if (!backdrop::active()) {
    QPalette sepPalette = inputSep->palette();
    sepPalette.setColor(QPalette::Window, theme().borderTertiary);
    inputSep->setPalette(sepPalette);
    inputSep->setAutoFillBackground(true);
  }
  inputSep->setVisible(!backdrop::active());
  layout->addWidget(inputSep);

  auto *inputRow = new QWidget(this);
  auto *inputLayout = new QHBoxLayout(inputRow);
  inputLayout->setContentsMargins(12, 4, 12, 8);
  inputLayout->setSpacing(8);
  auto *prompt = new QLabel(QStringLiteral("$"), inputRow);
  prompt->setFont(codeFont(11));
  QPalette promptPalette;
  promptPalette.setColor(QPalette::WindowText, theme().primary);
  prompt->setPalette(promptPalette);
  inputLayout->addWidget(prompt);
  input_ = new QLineEdit(inputRow);
  input_->setFrame(false);
  input_->setFont(codeFont(11));
  input_->setMaxLength(4000);
  input_->setEnabled(false);
  input_->setPlaceholderText(QStringLiteral("Type a command and press Enter"));
  QPalette inputPalette = input_->palette();
  inputPalette.setColor(QPalette::Base, Qt::transparent);
  inputPalette.setColor(QPalette::Text, theme().textPrimary);
  inputPalette.setColor(QPalette::PlaceholderText, theme().textMuted);
  inputPalette.setColor(QPalette::Highlight, theme().selection);
  input_->setPalette(inputPalette);
  input_->installEventFilter(this);
  inputLayout->addWidget(input_, 1);
  layout->addWidget(inputRow);

}

TerminalPanel::~TerminalPanel()
{
  if (process_) {
    QProcess *process = process_;
    process_ = nullptr;
    process->disconnect(this);
    process->kill();
    process->waitForFinished(1000);
    delete process;
  }
}

void TerminalPanel::setWorkingDirectory(const QString &path)
{
  workingDirectory_ = path;
  if (cwd_) cwd_->setText(path.isEmpty() ? QString() : QDir::toNativeSeparators(path));
}

void TerminalPanel::focusInput()
{
  if (input_ && input_->isEnabled()) input_->setFocus();
}

void TerminalPanel::ensureStarted()
{
  if (!process_) startSession();
  if (input_ && process_) input_->setFocus();
}

void TerminalPanel::setStatusRunning(bool running)
{
  if (!statusDot_)
    return;
  QPalette palette = statusDot_->palette();
  palette.setColor(QPalette::WindowText, running ? theme().success : theme().textMuted);
  statusDot_->setPalette(palette);
}

void TerminalPanel::closeSession()
{
  setStatusRunning(false);
  stopProcess();
  if (flushTimer_) flushTimer_->stop();
  buffer_.clear();
  flushedChars_ = 0;
  pendingTrim_ = 0;
  pendingEscape_.clear();
  pendingBytes_.clear();
  if (output_) output_->clear();
  if (cwd_) cwd_->setText(QString());
  if (input_) input_->setDisabled(true);
}

void TerminalPanel::stopProcess()
{
  if (!process_) return;
  stopping_ = true;
  QPointer<QProcess> process = process_;
  process_->closeWriteChannel();
  process_->terminate();
  QTimer::singleShot(800, this, [process] {
    if (process && process->state() != QProcess::NotRunning) process->kill();
  });
}

void TerminalPanel::startSession()
{
  if (process_) return;
  if (workingDirectory_.isEmpty() || !QFileInfo(workingDirectory_).isDir()) {
    const QString message = QStringLiteral("Open a workspace before starting a terminal");
    if (output_) output_->setPlainText(QStringLiteral("Terminal unavailable: ") + message + QLatin1Char('\n'));
    emit toastRequested(message, true);
    return;
  }

  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("TERM"), QStringLiteral("xterm-256color"));
  env.insert(QStringLiteral("COLORTERM"), QStringLiteral("truecolor"));
  env.insert(QStringLiteral("LAZYCHAT_TERMINAL"), QStringLiteral("1"));
  // PS1 is set in the shell command itself below: interactive bash
  // ignores an exported PS1 from the environment.
  env.remove(QStringLiteral("ELECTRON_RUN_AS_NODE"));

  process_ = new QProcess(this);
  process_->setWorkingDirectory(workingDirectory_);
  process_->setProcessEnvironment(env);
  process_->setProcessChannelMode(QProcess::SeparateChannels);

  const QString script = QStandardPaths::findExecutable(QStringLiteral("script"));
  if (!script.isEmpty()) {
    process_->setProgram(script);
    process_->setArguments({QStringLiteral("-qfec"),
                            QStringLiteral("PS1='$ ' exec /bin/bash --noprofile --norc -i"),
                            QStringLiteral("/dev/null")});
  } else {
    process_->setProgram(QStringLiteral("/bin/bash"));
    process_->setArguments({QStringLiteral("-c"),
                            QStringLiteral("PS1='$ ' exec /bin/bash --noprofile --norc -i")});
  }

  const auto forward = [this](const QByteArray &bytes) {
    pendingBytes_ += bytes;
    QString text;
    while (!pendingBytes_.isEmpty()) {
      const uchar lead = uchar(pendingBytes_.at(0));
      int len = 1;
      if (lead >= 0xf0) len = 4;
      else if (lead >= 0xe0) len = 3;
      else if (lead >= 0xc0) len = 2;
      if (pendingBytes_.size() < len) break;
      text += QString::fromUtf8(pendingBytes_.left(len));
      pendingBytes_.remove(0, len);
    }
    appendData(stripAnsi(text, pendingEscape_));
  };
  connect(process_, &QProcess::readyReadStandardOutput, this, [this, forward] {
    forward(process_->readAllStandardOutput());
  });
  connect(process_, &QProcess::readyReadStandardError, this, [this, forward] {
    forward(process_->readAllStandardError());
  });
  connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
    if (!process_) return;
    appendData(QStringLiteral("\n[terminal error] ") + process_->errorString() + QLatin1Char('\n'));
    // FailedToStart emits no finished(): free the dead process and clear
    // the pointer or startSession() stays wedged for the panel's lifetime.
    if (error == QProcess::FailedToStart) {
      process_->deleteLater();
      process_ = nullptr;
    }
  });
  connect(process_, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
    setStatusRunning(false);
    if (process_) {
      process_->deleteLater();
      process_ = nullptr;
    }
    if (input_) input_->setDisabled(true);
    if (!stopping_) {
      appendData(status == QProcess::NormalExit
                     ? QStringLiteral("\n[terminal exited with code %1]\n").arg(exitCode)
                     : QStringLiteral("\n[terminal exited]\n"));
    }
    stopping_ = false;
  });

  process_->start();
  setStatusRunning(true);
  if (cwd_) cwd_->setText(QDir::toNativeSeparators(workingDirectory_));
  if (input_) input_->setEnabled(true);
  // No banner line: it used to land glued onto the shell's first prompt.
}

void TerminalPanel::writeInput(const QString &data)
{
  if (!process_ || process_->state() != QProcess::Running) return;
  process_->write(data.toUtf8());
}

void TerminalPanel::appendData(const QString &text)
{
  if (text.isEmpty()) return;
  buffer_ += text;
  if (buffer_.size() > 400000) {
    const qsizetype cut = buffer_.size() - 300000;
    buffer_ = buffer_.mid(cut);
    pendingTrim_ += cut;
  }
  // Batch: process output can arrive in hundreds of chunks/sec (builds);
  // the old code reset the whole document via setPlainText(buffer_) on
  // every chunk — O(buffer) layout work per chunk. Accumulate and flush
  // the new suffix on a 16ms timer instead.
  if (!flushTimer_) {
    flushTimer_ = new QTimer(this);
    flushTimer_->setSingleShot(true);
    flushTimer_->setInterval(16);
    connect(flushTimer_, &QTimer::timeout, this, [this] { flushOutput(); });
  }
  if (!flushTimer_->isActive()) flushTimer_->start();
}

void TerminalPanel::flushOutput()
{
  if (!output_) return;
  if (pendingTrim_ > 0) {
    // Rare (only at the 400KB cap): one full resync keeps offsets exact
    // instead of splicing the document front by counted characters.
    pendingTrim_ = 0;
    output_->setPlainText(buffer_);
    flushedChars_ = buffer_.size();
  } else if (buffer_.size() > flushedChars_) {
    QTextCursor cursor(output_->document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(buffer_.mid(flushedChars_));
    flushedChars_ = buffer_.size();
  } else {
    return;
  }
  if (QScrollBar *bar = output_->verticalScrollBar()) bar->setValue(bar->maximum());
}

void TerminalPanel::submitLine()
{
  const QString value = input_ ? input_->text() : QString();
  history_.append(value);
  if (history_.size() > 80) history_ = history_.mid(history_.size() - 80);
  historyIndex_ = history_.size();
  if (input_) input_->clear();
  writeInput(value + QLatin1Char('\n'));
}

void TerminalPanel::runCommand(const QString &command)
{
  ensureStarted();
  if (!process_) return;
  history_.append(command);
  if (history_.size() > 80) history_ = history_.mid(history_.size() - 80);
  historyIndex_ = history_.size();
  writeInput(command + QLatin1Char('\n'));
}

bool TerminalPanel::eventFilter(QObject *watched, QEvent *event)
{
  if ((watched == output_ || watched == output_->viewport())
      && event->type() == QEvent::MouseButtonPress) {
    focusInput();
    return false;
  }
  if (watched == output_ && event->type() == QEvent::KeyPress && input_) {
    // Keys aimed at the read-only output (e.g. after a programmatic
    // focus) belong to the command input.
    focusInput();
    QCoreApplication::sendEvent(input_, event);
    return true;
  }
  if (watched != input_ || event->type() != QEvent::KeyPress) {
    return QWidget::eventFilter(watched, event);
  }
  auto *key = static_cast<QKeyEvent *>(event);
  if (!process_) return QWidget::eventFilter(watched, event);

  if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
    submitLine();
    return true;
  }
  if (key->key() == Qt::Key_Up) {
    if (history_.isEmpty()) return true;
    historyIndex_ = qMax(0, historyIndex_ - 1);
    input_->setText(history_.value(historyIndex_));
    input_->setCursorPosition(input_->text().size());
    return true;
  }
  if (key->key() == Qt::Key_Down) {
    historyIndex_ = qMin(history_.size(), historyIndex_ + 1);
    input_->setText(history_.value(historyIndex_));
    input_->setCursorPosition(input_->text().size());
    return true;
  }
  if (key->key() == Qt::Key_L && (key->modifiers() & Qt::ControlModifier)) {
    buffer_.clear();
    flushedChars_ = 0;
    pendingTrim_ = 0;
    if (output_) output_->clear();
    return true;
  }
  if (key->key() == Qt::Key_C && (key->modifiers() & Qt::ControlModifier)) {
    input_->clear();
    writeInput(QStringLiteral("\x03"));
    return true;
  }
  return QWidget::eventFilter(watched, event);
}

void TerminalPanel::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  const Theme &t = theme();
  const QRectF body = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  if (!backdrop::surface(this, painter, body, 10, backdrop::Level::Panel)) {
    painter.setPen(QPen(t.border, 1));
    painter.setBrush(t.bgContainer);
    painter.drawRoundedRect(body, 10, 10);
    painter.setPen(QPen(t.borderTertiary, 1));
    painter.drawLine(0, 33, width(), 33);
  }
}

} // namespace lazycoder

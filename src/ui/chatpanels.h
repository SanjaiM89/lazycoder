// Per-chat panels moved out of the main window so each ChatView owns its
// own goal bar, todo/plan/question/permission prompts and queued messages.
#pragma once

#include "core/theme.h"
#include "ui/icons.h"
#include "ui/markdown.h"
#include "ui/widgets.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCheckBox>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QString>
#include <QStringList>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>
#include <QWidget>

namespace lazycoder {

inline QLabel *makeLabel(const QString &text, const QColor &color, const QFont &font,
                         QWidget *parent = nullptr)
{
  auto *label = new QLabel(text, parent);
  label->setFont(font);
  QPalette palette;
  palette.setColor(QPalette::WindowText, color);
  label->setPalette(palette);
  return label;
}

class GoalBar : public QWidget {
public:
  explicit GoalBar(QWidget *parent = nullptr) : QWidget(parent)
  {
    setFixedHeight(30);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(9, 0, 4, 0);
    layout->setSpacing(6);
    auto *glyph = new QLabel(this);
    glyph->setPixmap(iconPixmap(QStringLiteral("target"), 12, theme().primary));
    phase = makeLabel(QStringLiteral("Active"), theme().primary, uiFont(10, QFont::DemiBold), this);
    objective = makeLabel(QString(), theme().textSecondary, uiFont(11), this);
    objective->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toggle = new IconButton(QStringLiteral("pause"), 11, this);
    toggle->setFixedSize(24, 24);
    toggle->setToolTip(QStringLiteral("Pause goal"));
    edit = new IconButton(QStringLiteral("edit"), 11, this);
    edit->setFixedSize(24, 24);
    edit->setToolTip(QStringLiteral("Edit goal"));
    clear = new IconButton(QStringLiteral("trash"), 11, this);
    clear->setFixedSize(24, 24);
    clear->setToolTip(QStringLiteral("Clear goal"));
    layout->addWidget(glyph);
    layout->addWidget(phase);
    layout->addWidget(objective, 1);
    layout->addWidget(toggle);
    layout->addWidget(edit);
    layout->addWidget(clear);
    repaintOnThemeChange(this);
  }

  QLabel *phase = nullptr;
  QLabel *objective = nullptr;
  IconButton *toggle = nullptr;
  IconButton *edit = nullptr;
  IconButton *clear = nullptr;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.primarySoft, 1));
    painter.setBrush(t.primarySofter);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
  }
};

// T3 ComposerPendingUserInputPanel: structured question card above the
// composer. One question at a time (n/N), radio or checkbox options with
// descriptions + number shortcuts, custom free-text answer, single-select
// auto-advance. The owning turn stays paused until Submit/Dismiss.
class QuestionPanel : public QWidget {
public:
  explicit QuestionPanel(QWidget *parent = nullptr) : QWidget(parent)
  {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(12, 9, 12, 9);
    root->setSpacing(6);

    auto *headRow = new QHBoxLayout;
    headRow->setSpacing(8);
    header_ = makeLabel(QString(), theme().textPrimary, uiFont(11, QFont::DemiBold), this);
    count_ = makeLabel(QString(), theme().textMuted, uiFont(10), this);
    collapseBtn_ = new IconButton(QStringLiteral("chevron-down"), 11, this);
    collapseBtn_->setFixedSize(24, 24);
    collapseBtn_->setToolTip(QStringLiteral("Hide the question and its options"));
    connect(collapseBtn_, &QAbstractButton::clicked, this, [this] {
      collapsed_ = !collapsed_;
      collapseBtn_->setIconName(collapsed_ ? QStringLiteral("chevron-right") : QStringLiteral("chevron-down"));
      collapseBtn_->setToolTip(collapsed_ ? QStringLiteral("Show the question and its options")
                                          : QStringLiteral("Hide the question and its options"));
      applyCollapsed();
    });
    auto *dismiss = new IconButton(QStringLiteral("x"), 11, this);
    dismiss->setFixedSize(24, 24);
    dismiss->setToolTip(QStringLiteral("Dismiss question without answering"));
    connect(dismiss, &QAbstractButton::clicked, this, [this] { finish(false, QJsonObject{}); });
    headRow->addWidget(header_);
    headRow->addWidget(count_);
    headRow->addStretch(1);
    headRow->addWidget(collapseBtn_);
    headRow->addWidget(dismiss);
    root->addLayout(headRow);

    question_ = new QTextEdit(this);
    question_->setReadOnly(true);
    question_->setFrameShape(QFrame::NoFrame);
    question_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    question_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    question_->viewport()->setAutoFillBackground(false);
    question_->document()->setDocumentMargin(0);
    root->addWidget(question_);

    optionsHost_ = new QWidget(this);
    optionsLayout_ = new QVBoxLayout(optionsHost_);
    optionsLayout_->setContentsMargins(0, 0, 0, 0);
    optionsLayout_->setSpacing(2);
    root->addWidget(optionsHost_);

    preview_ = makeLabel(QString(), theme().textMuted, uiFont(11), this);
    preview_->setWordWrap(true);
    preview_->hide();
    root->addWidget(preview_);

    custom_ = new QLineEdit(this);
    custom_->setPlaceholderText(QStringLiteral("Type your own answer…"));
    custom_->setFont(uiFont(12));
    connect(custom_, &QLineEdit::textChanged, this, [this](const QString &text) {
      if (questions_.isEmpty()) return;
      customs_[currentId()] = text;
      if (!text.trimmed().isEmpty()) clearSelections();
      updateFooter();
    });
    connect(custom_, &QLineEdit::returnPressed, this, [this] {
      if (index_ + 1 < questions_.size())
        advance();
      else if (allAnswered())
        finish(true, collectedAnswers());
    });
    root->addWidget(custom_);

    auto *footRow = new QHBoxLayout;
    back_ = new QPushButton(QStringLiteral("Back"), this);
    next_ = new QPushButton(QStringLiteral("Next"), this);
    submit_ = new QPushButton(QStringLiteral("Submit answers"), this);
    connect(back_, &QAbstractButton::clicked, this, [this] {
      if (index_ > 0) {
        --index_;
        render();
      }
    });
    connect(next_, &QAbstractButton::clicked, this, [this] { advance(); });
    connect(submit_, &QAbstractButton::clicked, this, [this] { finish(true, collectedAnswers()); });
    footRow->addWidget(back_);
    footRow->addStretch(1);
    footRow->addWidget(next_);
    footRow->addWidget(submit_);
    root->addLayout(footRow);

    repaintOnThemeChange(this);
    qApp->installEventFilter(this);
    hide();
  }

  std::function<void(const QString &, const QJsonObject &, bool)> onAnswer;

  void present(const QString &toolCallId, const QJsonArray &questions)
  {
    toolCallId_ = toolCallId;
    questions_ = questions;
    index_ = 0;
    collapsed_ = false;
    if (collapseBtn_) collapseBtn_->setIconName(QStringLiteral("chevron-down"));
    selections_.clear();
    customs_.clear();
    render();
    show();
    raise();
  }

  void finish(bool answered, const QJsonObject &answers)
  {
    const QString id = toolCallId_;
    hide();
    toolCallId_.clear();
    questions_ = QJsonArray();
    if (onAnswer && !id.isEmpty()) onAnswer(id, answers, !answered);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.primarySoft, 1));
    painter.setBrush(t.bgElevated);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
  }

  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (event->type() == QEvent::KeyPress && isVisible() && !questions_.isEmpty()) {
      auto *key = static_cast<QKeyEvent *>(event);
      // T3 guard: plain digits only outside text editing; inside any editor
      // (custom box or the composer itself) require Alt+digit.
      const bool editing = qobject_cast<QLineEdit *>(watched) || qobject_cast<QTextEdit *>(watched)
          || qobject_cast<QPlainTextEdit *>(watched);
      const bool shortcutOk = editing ? (key->modifiers() & Qt::AltModifier)
                                      : !(key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier));
      if (shortcutOk && key->key() >= Qt::Key_1 && key->key() <= Qt::Key_9) {
        const int optionIndex = key->key() - Qt::Key_1;
        const QJsonArray options = current().value(QStringLiteral("options")).toArray();
        if (optionIndex < options.size()) {
          setOptionChecked(options[optionIndex].toObject().value(QStringLiteral("label")).toString(), true);
          return true;
        }
      }
    }
    return QWidget::eventFilter(watched, event);
  }

private:
  QString currentId() const { return current().value(QStringLiteral("id")).toString(); }
  QJsonObject current() const
  {
    return (index_ >= 0 && index_ < questions_.size()) ? questions_[index_].toObject() : QJsonObject{};
  }
  bool currentAnswered() const
  {
    return !customs_.value(currentId()).trimmed().isEmpty() || !selections_.value(currentId()).isEmpty();
  }
  bool allAnswered() const
  {
    for (const QJsonValue &value : questions_) {
      const QString id = value.toObject().value(QStringLiteral("id")).toString();
      if (customs_.value(id).trimmed().isEmpty() && selections_.value(id).isEmpty()) return false;
    }
    return true;
  }
  QJsonObject collectedAnswers() const
  {
    QJsonObject answers;
    for (const QJsonValue &value : questions_) {
      const QString id = value.toObject().value(QStringLiteral("id")).toString();
      const QString custom = customs_.value(id).trimmed();
      answers[id] = custom.isEmpty() ? selections_.value(id).join(QStringLiteral(", ")) : custom;
    }
    return answers;
  }
  void clearSelections()
  {
    selections_.remove(currentId());
    suppressToggle_ = true;
    for (auto *button : findChildren<QAbstractButton *>()) {
      if (auto *radio = qobject_cast<QRadioButton *>(button)) radio->setChecked(false);
      if (auto *check = qobject_cast<QCheckBox *>(button)) check->setChecked(false);
    }
    suppressToggle_ = false;
  }
  void advance()
  {
    if (index_ + 1 < questions_.size()) {
      ++index_;
      render();
    }
  }
  void setOptionChecked(const QString &label, bool checked)
  {
    if (suppressToggle_ || label.isEmpty() || questions_.isEmpty()) return;
    const bool multi = current().value(QStringLiteral("multiSelect")).toBool(false);
    customs_.remove(currentId());
    custom_->clear();
    QStringList &selected = selections_[currentId()];
    if (multi) {
      if (checked && !selected.contains(label)) selected.append(label);
      if (!checked) selected.removeAll(label);
    } else {
      selected = checked ? QStringList{label} : QStringList{};
      render(); // resync radio checks
      if (checked) {
        // T3: single-select auto-advances after a beat.
        QTimer::singleShot(200, this, [this] {
          if (index_ + 1 < questions_.size())
            advance();
          else
            updateFooter();
        });
      }
      return;
    }
    updatePreview();
    updateFooter();
  }
  void updatePreview()
  {
    preview_->hide();
    for (const QJsonValue &value : current().value(QStringLiteral("options")).toArray()) {
      const QJsonObject option = value.toObject();
      if (!selections_.value(currentId()).contains(option.value(QStringLiteral("label")).toString())) continue;
      const QString previewText = option.value(QStringLiteral("preview")).toString();
      if (!previewText.isEmpty()) {
        preview_->setText(previewText);
        if (!collapsed_) preview_->show();
      }
      break;
    }
  }

  void applyCollapsed()
  {
    question_->setVisible(!collapsed_);
    optionsHost_->setVisible(!collapsed_);
    custom_->setVisible(!collapsed_);
    back_->setVisible(!collapsed_ && index_ > 0);
    next_->setVisible(!collapsed_ && index_ + 1 < questions_.size());
    submit_->setVisible(!collapsed_ && index_ + 1 >= questions_.size());
    preview_->setVisible(!collapsed_ && !preview_->text().isEmpty());
  }
  void updateFooter()
  {
    back_->setVisible(index_ > 0);
    next_->setVisible(index_ + 1 < questions_.size());
    next_->setEnabled(currentAnswered());
    submit_->setVisible(index_ + 1 >= questions_.size());
    submit_->setEnabled(allAnswered());
  }
  void render()
  {
    while (optionsLayout_->count() > 0) {
      QLayoutItem *item = optionsLayout_->takeAt(0);
      if (item->widget()) item->widget()->deleteLater();
      delete item;
    }
    delete group_;
    group_ = new QButtonGroup(optionsHost_);
    const QJsonObject question = current();
    header_->setText(question.value(QStringLiteral("header")).toString());
    count_->setText(questions_.size() > 1
                        ? QStringLiteral("%1/%2").arg(index_ + 1).arg(questions_.size())
                        : QString());
    {
      MarkdownRenderer renderer(theme());
      renderer.render(question_->document(), question.value(QStringLiteral("question")).toString());
      question_->document()->adjustSize();
      const int docH = int(question_->document()->size().height()) + 6;
      question_->setFixedHeight(qBound(22, docH, 150));
    }
    const bool multi = question.value(QStringLiteral("multiSelect")).toBool(false);
    const QStringList selected = selections_.value(currentId());
    const QJsonArray options = question.value(QStringLiteral("options")).toArray();
    for (int i = 0; i < options.size(); ++i) {
      const QJsonObject option = options[i].toObject();
      const QString label = option.value(QStringLiteral("label")).toString();
      auto *cell = new QWidget(optionsHost_);
      auto *cellLayout = new QVBoxLayout(cell);
      cellLayout->setContentsMargins(2, 2, 2, 2);
      cellLayout->setSpacing(1);
      auto *row = new QHBoxLayout;
      row->setSpacing(8);
      QAbstractButton *button = nullptr;
      const bool isChecked = selected.contains(label);
      if (multi) {
        auto *check = new QCheckBox(cell);
        check->setChecked(isChecked);
        button = check;
        connect(check, &QCheckBox::toggled, this, [this, label](bool on) { setOptionChecked(label, on); });
      } else {
        auto *radio = new QRadioButton(cell);
        radio->setChecked(isChecked);
        group_->addButton(radio);
        button = radio;
        connect(radio, &QRadioButton::toggled, this, [this, label](bool on) {
          if (on) setOptionChecked(label, true);
        });
      }
      auto *texts = new QVBoxLayout;
      texts->setSpacing(0);
      texts->addWidget(button);
      // The button carries no text; the label sits beside the indicator.
      button->setText(label);
      button->setFont(uiFont(12, QFont::DemiBold));
      const QString description = option.value(QStringLiteral("description")).toString();
      if (!description.isEmpty() && description != label) {
        texts->addWidget(makeLabel(description, theme().textMuted, uiFont(11), cell));
      }
      row->addLayout(texts, 1);
      if (i < 9) row->addWidget(makeLabel(QString::number(i + 1), theme().textMuted, uiFont(10), cell));
      cellLayout->addLayout(row);
      optionsLayout_->addWidget(cell);
    }
    const QSignalBlocker blocker(custom_);
    custom_->setText(customs_.value(currentId()));
    updatePreview();
    updateFooter();
    applyCollapsed();
  }

  QLabel *header_ = nullptr;
  QLabel *count_ = nullptr;
  IconButton *collapseBtn_ = nullptr;
  QTextEdit *question_ = nullptr;
  bool collapsed_ = false;
  QWidget *optionsHost_ = nullptr;
  QVBoxLayout *optionsLayout_ = nullptr;
  QLabel *preview_ = nullptr;
  QLineEdit *custom_ = nullptr;
  QPushButton *back_ = nullptr;
  QPushButton *next_ = nullptr;
  QPushButton *submit_ = nullptr;
  QButtonGroup *group_ = nullptr;
  QString toolCallId_;
  QJsonArray questions_;
  int index_ = 0;
  QHash<QString, QStringList> selections_;
  QHash<QString, QString> customs_;
  bool suppressToggle_ = false;
};
// Antigravity-style Queued Messages card placed right above the composer:
// collapsible header with count badge + status subtitle, and per-message
// rows with optional image thumbnail + Send now / Edit / Delete actions.
class QueuedMessagesPanel : public QWidget {
public:
  struct Entry {
    QString content;
    QJsonArray attachments;
  };

  explicit QueuedMessagesPanel(QWidget *parent = nullptr) : QWidget(parent)
  {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    head_ = new QWidget(this);
    head_->setFixedHeight(34);
    head_->setCursor(Qt::PointingHandCursor);
    head_->setAttribute(Qt::WA_Hover);
    auto *headLayout = new QHBoxLayout(head_);
    headLayout->setContentsMargins(12, 0, 10, 0);
    headLayout->setSpacing(8);

    title_ = new QLabel(QStringLiteral("Queued Messages"), head_);
    title_->setFont(uiFont(12, QFont::Medium));
    headLayout->addWidget(title_);

    countBadge_ = new QLabel(QStringLiteral("0"), head_);
    countBadge_->setFont(uiFont(10, QFont::DemiBold));
    countBadge_->setAlignment(Qt::AlignCenter);
    countBadge_->setFixedHeight(18);
    countBadge_->setMinimumWidth(18);
    headLayout->addWidget(countBadge_);

    subtitle_ = new QLabel(QStringLiteral("Sends after agent finishes working"), head_);
    subtitle_->setFont(uiFont(11));
    subtitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    headLayout->addWidget(subtitle_, 1);

    chevron_ = new QLabel(head_);
    chevron_->setFixedSize(14, 14);
    chevron_->setAlignment(Qt::AlignCenter);
    headLayout->addWidget(chevron_);

    head_->installEventFilter(this);
    root->addWidget(head_);

    body_ = new QWidget(this);
    bodyLayout_ = new QVBoxLayout(body_);
    bodyLayout_->setContentsMargins(0, 0, 0, 4);
    bodyLayout_->setSpacing(0);
    root->addWidget(body_);

    applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] { applyTheme(); });
    hide();
  }

  void setEntries(const QVector<Entry> &entries, const QString &subtitle = QString())
  {
    if (entries.isEmpty()) {
      entries_.clear();
      hide();
      return;
    }
    entries_ = entries;
    countBadge_->setText(QString::number(entries_.size()));
    subtitle_->setText(subtitle.isEmpty()
                           ? QStringLiteral("Sends after agent finishes working")
                           : subtitle);
    rebuildRows();
    body_->setVisible(expanded_);
    updateChevron();
    applyTheme();
    show();
    updateGeometry();
    update();
  }

  std::function<void(int)> onSendNow;
  std::function<void(int)> onEdit;
  std::function<void(int)> onDelete;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override
  {
    if (watched == head_ && event->type() == QEvent::MouseButtonRelease) {
      auto *me = static_cast<QMouseEvent *>(event);
      if (me->button() == Qt::LeftButton) {
        expanded_ = !expanded_;
        body_->setVisible(expanded_);
        updateChevron();
        updateGeometry();
        update();
        return true;
      }
    }
    return QWidget::eventFilter(watched, event);
  }

  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.border, 1));
    painter.setBrush(t.bgContainer);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 11, 11);
    if (expanded_ && !entries_.isEmpty()) {
      painter.setPen(QPen(t.borderTertiary, 1));
      painter.drawLine(QPointF(1, 34), QPointF(width() - 1, 34));
    }
  }

private:
  void applyTheme()
  {
    const Theme &t = theme();
    QPalette tp;
    tp.setColor(QPalette::WindowText, t.textPrimary);
    title_->setPalette(tp);
    QPalette sp;
    sp.setColor(QPalette::WindowText, t.textMuted);
    subtitle_->setPalette(sp);
    countBadge_->setStyleSheet(
        QStringLiteral("background: %1; color: %2; border-radius: 9px; padding: 0 5px;")
            .arg(t.bgMuted.name(), t.textSecondary.name()));
    updateChevron();
    update();
  }

  void updateChevron()
  {
    chevron_->setPixmap(iconPixmap(
        expanded_ ? QStringLiteral("chevron-down") : QStringLiteral("chevron-right"),
        12, theme().textTertiary, devicePixelRatioF()));
  }

  QPixmap thumbnailFor(const QJsonArray &attachments) const
  {
    for (const QJsonValue &val : attachments) {
      const QJsonObject obj = val.toObject();
      const QString mime = obj.value(QStringLiteral("mime")).toString();
      if (!mime.startsWith(QStringLiteral("image/"))) continue;
      QImage img;
      const QString dataUrl = obj.value(QStringLiteral("dataUrl")).toString();
      const int comma = dataUrl.indexOf(QLatin1Char(','));
      if (comma > 0) img.loadFromData(QByteArray::fromBase64(dataUrl.mid(comma + 1).toLatin1()));
      if (img.isNull()) {
        const QString path = obj.value(QStringLiteral("path")).toString();
        if (!path.isEmpty()) img.load(path);
      }
      if (!img.isNull()) {
        const QImage scaled = img.scaled(22, 22, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        const int x = qMax(0, (scaled.width() - 22) / 2);
        const int y = qMax(0, (scaled.height() - 22) / 2);
        QImage cropped = scaled.copy(x, y, qMin(22, scaled.width()), qMin(22, scaled.height()));
        QPixmap out(22, 22);
        out.fill(Qt::transparent);
        QPainter p(&out);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath clip;
        clip.addRoundedRect(QRectF(0, 0, 22, 22), 5, 5);
        p.setClipPath(clip);
        p.drawImage(0, 0, cropped);
        return out;
      }
    }
    return QPixmap();
  }

  void rebuildRows()
  {
    while (bodyLayout_->count() > 0) {
      QLayoutItem *item = bodyLayout_->takeAt(0);
      if (QWidget *w = item->widget()) w->deleteLater();
      delete item;
    }
    const Theme &t = theme();
    for (int i = 0; i < entries_.size(); ++i) {
      const Entry &entry = entries_[i];
      auto *row = new QWidget(body_);
      row->setFixedHeight(36);
      auto *rl = new QHBoxLayout(row);
      rl->setContentsMargins(12, 0, 8, 0);
      rl->setSpacing(8);

      const QPixmap thumb = thumbnailFor(entry.attachments);
      if (!thumb.isNull()) {
        auto *thumbLabel = new QLabel(row);
        thumbLabel->setFixedSize(22, 22);
        thumbLabel->setPixmap(thumb);
        rl->addWidget(thumbLabel);
      }

      QString preview = entry.content.simplified();
      if (preview.isEmpty() && !entry.attachments.isEmpty())
        preview = QStringLiteral("[%1 attachment%2]").arg(entry.attachments.size())
                      .arg(entry.attachments.size() == 1 ? QString() : QStringLiteral("s"));
      auto *label = makeLabel(preview, t.textPrimary, uiFont(12));
      label->setWordWrap(false);
      label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      label->setToolTip(entry.content);
      rl->addWidget(label, 1);

      const auto makeBtn = [row](const QString &icon, const QString &tip) {
        auto *b = new IconButton(icon, 13, row);
        b->setFixedSize(24, 24);
        b->setRadius(6);
        b->setToolTip(tip);
        return b;
      };
      auto *sendBtn = makeBtn(QStringLiteral("arrow-right"), QStringLiteral("Send now"));
      auto *editBtn = makeBtn(QStringLiteral("edit"), QStringLiteral("Edit queued message"));
      auto *delBtn = makeBtn(QStringLiteral("trash"), QStringLiteral("Delete queued message"));
      connect(sendBtn, &QAbstractButton::clicked, this, [this, i] { if (onSendNow) onSendNow(i); });
      connect(editBtn, &QAbstractButton::clicked, this, [this, i] { if (onEdit) onEdit(i); });
      connect(delBtn, &QAbstractButton::clicked, this, [this, i] { if (onDelete) onDelete(i); });
      rl->addWidget(sendBtn);
      rl->addWidget(editBtn);
      rl->addWidget(delBtn);
      bodyLayout_->addWidget(row);
    }
  }

  QWidget *head_ = nullptr;
  QLabel *title_ = nullptr;
  QLabel *countBadge_ = nullptr;
  QLabel *subtitle_ = nullptr;
  QLabel *chevron_ = nullptr;
  QWidget *body_ = nullptr;
  QVBoxLayout *bodyLayout_ = nullptr;
  QVector<Entry> entries_;
  bool expanded_ = true;
};

// T3-style pending approval: gated tool paused awaiting Deny, Allow once,
// Allow for this task, and (for non-sensitive MCP tools) Always allow.
class PermissionPanel : public QWidget {
public:
  explicit PermissionPanel(QWidget *parent = nullptr) : QWidget(parent)
  {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(12, 9, 12, 9);
    root->setSpacing(6);
    title_ = makeLabel(QString(), theme().textPrimary, uiFont(12, QFont::DemiBold), this);
    root->addWidget(title_);
    description_ = makeLabel(QString(), theme().textSecondary, uiFont(12), this);
    description_->setWordWrap(true);
    root->addWidget(description_);
    auto *buttons = new QHBoxLayout;
    auto *deny = new QPushButton(QStringLiteral("Deny"), this);
    auto *once = new QPushButton(QStringLiteral("Allow once"), this);
    auto *session = new QPushButton(QStringLiteral("Allow for this task"), this);
    auto *always = new QPushButton(QStringLiteral("Always allow this tool"), this);
    deny_ = deny;
    once_ = once;
    session_ = session;
    always_ = always;
    connect(deny, &QPushButton::clicked, this, [this] { decide(0); });
    connect(once, &QPushButton::clicked, this, [this] { decide(1); });
    connect(session, &QPushButton::clicked, this, [this] { decide(2); });
    connect(always, &QPushButton::clicked, this, [this] { decide(3); });
    buttons->addWidget(deny);
    buttons->addStretch(1);
    buttons->addWidget(once);
    buttons->addWidget(session);
    buttons->addWidget(always);
    root->addLayout(buttons);
    repaintOnThemeChange(this);
    hide();
  }

  std::function<void(const QString &, int)> onDecision;

  void present(const QString &toolCallId, const QString &kind, const QString &description)
  {
    toolCallId_ = toolCallId;
    const bool mcp = kind == QStringLiteral("mcp");
    const bool sensitive = kind == QStringLiteral("mcp-sensitive");
    const bool oneShot = sensitive
        || kind == QStringLiteral("background image generation");
    if (sensitive) {
      title_->setText(QStringLiteral("Confirm sensitive MCP tool action?"));
    } else if (mcp) {
      title_->setText(QStringLiteral("Allow this MCP tool action?"));
    } else {
      title_->setText(QStringLiteral("Allow this %1 action?").arg(kind));
    }
    // Sensitive MCP actions (spending money/credits or running code in
    // another app) only offer a fresh Allow once / Deny confirmation.
    session_->setVisible(!oneShot);
    always_->setVisible(mcp);
    session_->setDefault(!mcp && !oneShot);
    once_->setDefault(mcp || oneShot);
    description_->setText(description);
    show();
    raise();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.primarySoft, 1));
    painter.setBrush(t.bgElevated);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
  }

private:
  void decide(int decision)
  {
    const QString id = toolCallId_;
    hide();
    toolCallId_.clear();
    if (onDecision && !id.isEmpty()) onDecision(id, decision);
  }
  QLabel *title_ = nullptr;
  QLabel *description_ = nullptr;
  QPushButton *deny_ = nullptr;
  QPushButton *once_ = nullptr;
  QPushButton *session_ = nullptr;
  QPushButton *always_ = nullptr;
  QString toolCallId_;
};

// Plan proposal (Plan mode): the exit_plan markdown rendered above the
// composer with optional feedback; Approve switches the task to Agent mode.
class PlanPanel : public QWidget {
public:
  explicit PlanPanel(QWidget *parent = nullptr) : QWidget(parent)
  {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(12, 9, 12, 9);
    root->setSpacing(6);
    title_ = makeLabel(QStringLiteral("Plan proposal"), theme().textPrimary, uiFont(12, QFont::DemiBold), this);
    root->addWidget(title_);
    planView_ = new QTextEdit(this);
    planView_->setReadOnly(true);
    planView_->setFrameShape(QFrame::NoFrame);
    planView_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    planView_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    planView_->viewport()->setAutoFillBackground(false);
    planView_->document()->setDocumentMargin(0);
    root->addWidget(planView_);
    feedback_ = new QLineEdit(this);
    feedback_->setPlaceholderText(QStringLiteral("Optional feedback for the agent…"));
    feedback_->setFont(uiFont(12));
    root->addWidget(feedback_);
    auto *buttons = new QHBoxLayout;
    auto *reject = new QPushButton(QStringLiteral("Reject"), this);
    auto *approve = new QPushButton(QStringLiteral("Approve plan"), this);
    approve->setDefault(true);
    connect(reject, &QPushButton::clicked, this, [this] { decide(false); });
    connect(approve, &QPushButton::clicked, this, [this] { decide(true); });
    buttons->addWidget(reject);
    buttons->addStretch(1);
    buttons->addWidget(approve);
    root->addLayout(buttons);
    repaintOnThemeChange(this);
    hide();
  }

  std::function<void(const QString &, bool, const QString &)> onAnswer;

  void present(const QString &toolCallId, const QString &planMarkdown)
  {
    toolCallId_ = toolCallId;
    MarkdownRenderer renderer(theme());
    renderer.render(planView_->document(), planMarkdown);
    planView_->document()->adjustSize();
    const int docH = int(planView_->document()->size().height()) + 6;
    planView_->setFixedHeight(qBound(22, docH, 220));
    feedback_->clear();
    show();
    raise();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.primarySoft, 1));
    painter.setBrush(t.bgElevated);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
  }

private:
  void decide(bool approved)
  {
    const QString id = toolCallId_;
    const QString feedback = feedback_->text().trimmed();
    hide();
    toolCallId_.clear();
    if (onAnswer && !id.isEmpty()) onAnswer(id, approved, feedback);
  }
  QLabel *title_ = nullptr;
  QTextEdit *planView_ = nullptr;
  QLineEdit *feedback_ = nullptr;
  QString toolCallId_;
};

// Standing todo list (DSH todo/write projection): whole-list snapshots
// rendered above the composer while work remains; hidden when empty/done.
class TodoPanel : public QWidget {
public:
  explicit TodoPanel(QWidget *parent = nullptr) : QWidget(parent)
  {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(12, 8, 12, 8);
    root->setSpacing(4);
    header_ = makeLabel(QString(), theme().textPrimary, uiFont(11, QFont::DemiBold), this);
    root->addWidget(header_);
    rowsHost_ = new QWidget(this);
    rowsLayout_ = new QVBoxLayout(rowsHost_);
    rowsLayout_->setContentsMargins(0, 0, 0, 0);
    rowsLayout_->setSpacing(1);
    root->addWidget(rowsHost_);
    repaintOnThemeChange(this);
    hide();
  }

  void setTodos(const QJsonArray &todos)
  {
    while (rowsLayout_->count() > 0) {
      QLayoutItem *item = rowsLayout_->takeAt(0);
      if (item->widget()) item->widget()->deleteLater();
      delete item;
    }
    int completed = 0;
    for (const QJsonValue &value : todos) {
      if (value.toObject().value(QStringLiteral("status")).toString() == QStringLiteral("completed")) ++completed;
    }
    if (todos.isEmpty() || completed == todos.size()) {
      hide();
      return;
    }
    header_->setText(QStringLiteral("Tasks · %1/%2 done").arg(completed).arg(todos.size()));
    for (const QJsonValue &value : todos) {
      const QJsonObject item = value.toObject();
      const QString status = item.value(QStringLiteral("status")).toString();
      auto *row = new QWidget(rowsHost_);
      auto *rowLayout = new QHBoxLayout(row);
      rowLayout->setContentsMargins(0, 0, 0, 0);
      rowLayout->setSpacing(8);
      auto *glyph = makeLabel(status == QStringLiteral("completed") ? QStringLiteral("✓")
                                : status == QStringLiteral("in_progress") ? QStringLiteral("▸")
                                                                           : QStringLiteral("○"),
                              theme().textMuted, uiFont(11, QFont::DemiBold), row);
      QPalette glyphPalette;
      glyphPalette.setColor(QPalette::WindowText,
                            status == QStringLiteral("completed") ? theme().success
                            : status == QStringLiteral("in_progress") ? theme().primary
                                                                      : theme().textMuted);
      glyph->setPalette(glyphPalette);
      auto *text = makeLabel(item.value(QStringLiteral("content")).toString(),
                             status == QStringLiteral("completed") ? theme().textMuted
                             : status == QStringLiteral("in_progress") ? theme().textPrimary
                                                                       : theme().textSecondary,
                             uiFont(12), row);
      if (status == QStringLiteral("completed")) {
        QFont font = text->font();
        font.setStrikeOut(true);
        text->setFont(font);
      }
      rowLayout->addWidget(glyph);
      rowLayout->addWidget(text, 1);
      rowsLayout_->addWidget(row);
    }
    show();
    raise();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.borderTertiary, 1));
    painter.setBrush(t.bgElevated);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
  }

private:
  QLabel *header_ = nullptr;
  QWidget *rowsHost_ = nullptr;
  QVBoxLayout *rowsLayout_ = nullptr;
};

} // namespace lazycoder

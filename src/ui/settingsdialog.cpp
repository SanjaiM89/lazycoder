#include "ui/settingsdialog.h"

#include "agent/swarm.h"

#include "ui/authwindow.h"

#include <QShowEvent>

#include "core/logger.h"
#include "core/hig.h"
#include "core/paths.h"
#include "core/permissions.h"
#include "core/theme.h"
#include "ui/glassbutton.h"
#include "ui/glassdialog.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QDateTime>
#include <QEvent>
#include <QEventLoop>
#include <QSlider>
#include <QTimer>
#include <QClipboard>
#include <QInputDialog>
#include <QApplication>
#include <QDesktopServices>
#include <QGridLayout>
#include <QOperatingSystemVersion>
#include <QShortcut>
#include <QSysInfo>
#include <QTextDocumentFragment>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QGuiApplication>
#include <QScreen>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSaveFile>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTextEdit>
#include <QVBoxLayout>

#include <functional>

namespace lazycoder {

// .switch: 29x17 pill track (border off, primary on), 13px knob.
class SwitchButton : public QAbstractButton {
public:
  explicit SwitchButton(QWidget *parent = nullptr) : QAbstractButton(parent)
  {
    setCheckable(true);
    setFixedSize(29, 17);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    timer_.setInterval(16);
    connect(&timer_, &QTimer::timeout, this, [this] {
      const qreal target = isChecked() ? 1.0 : 0.0;
      if (qAbs(knob_ - target) < 0.08) {
        knob_ = target;
        timer_.stop();
      } else {
        knob_ += (target - knob_) * 0.4;
      }
      update();
    });
    connect(this, &QAbstractButton::toggled, this, [this](bool) { timer_.start(); });
    repaintOnThemeChange(this);
  }

  void initChecked(bool on)
  {
    setChecked(on);
    knob_ = on ? 1.0 : 0.0;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(Qt::NoPen);
    painter.setBrush(isChecked() ? t.primary : t.border);
    painter.drawRoundedRect(QRectF(0, 0, 29, 17), 8.5, 8.5);
    painter.setBrush(isChecked() ? t.primaryFg : QColor(QStringLiteral("#ffffff")));
    painter.drawEllipse(QRectF(2 + knob_ * 12, 2, 13, 13));
    if (hasFocus()) {
      painter.setPen(QPen(t.primary, 1.5));
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(QRectF(0.75, 0.75, 27.5, 15.5), 8, 8);
    }
  }

private:
  QTimer timer_;
  qreal knob_ = 0.0;
};


namespace {

// Glass dialog with masked password-style fields (master-password reset
// flow). Returns false on cancel; fields' texts land in *values.
bool promptGlassFields(QWidget *parent, const QString &title, const QString &description,
                       const QStringList &placeholders, const QString &acceptLabel,
                       QStringList *values)
{
  auto *dialog = new GlassDialog(parent);
  dialog->setTitle(title);
  dialog->setDescription(description);
  auto *content = new QWidget(dialog);
  auto *layout = new QVBoxLayout(content);
  layout->setContentsMargins(0, 6, 0, 0);
  layout->setSpacing(8);
  QVector<QLineEdit *> edits;
  for (const QString &placeholder : placeholders) {
    auto *edit = new QLineEdit(content);
    edit->setEchoMode(QLineEdit::Password);
    edit->setPlaceholderText(placeholder);
    edit->setFont(uiFont(13));
    layout->addWidget(edit);
    edits.append(edit);
  }
  dialog->setContentWidget(content);
  auto *cancel = new GlassButton(QStringLiteral("Cancel"), dialog);
  auto *accept = new GlassButton(acceptLabel, dialog);
  dialog->setActions({cancel, accept});
  dialog->setControlled(true);
  QObject::connect(dialog, &GlassDialog::openChangeRequested, dialog, &GlassDialog::setOpen);
  bool accepted = false;
  QObject::connect(cancel, &QAbstractButton::clicked, dialog, [dialog] { dialog->setOpen(false); });
  QObject::connect(accept, &QAbstractButton::clicked, dialog, [dialog, &accepted] {
    accepted = true;
    dialog->setOpen(false);
  });
  for (QLineEdit *edit : edits)
    QObject::connect(edit, &QLineEdit::returnPressed, accept, &QAbstractButton::click);
  QEventLoop loop;
  QObject::connect(dialog, &GlassDialog::openChanged, &loop, [&loop](bool open) {
    if (!open) QTimer::singleShot(170, &loop, &QEventLoop::quit);
  });
  QObject::connect(dialog, &QObject::destroyed, &loop, &QEventLoop::quit);
  dialog->setOpen(true);
  if (!edits.isEmpty()) edits.first()->setFocus();
  loop.exec();
  if (accepted) {
    values->clear();
    for (const QLineEdit *edit : edits) values->append(edit->text());
  }
  dialog->deleteLater();
  return accepted;
}

// Website-token claim checks live in authwindow.cpp
// (decodeWebsiteTokenClaims): exp + email for identity matching; the
// vault reset itself is cryptographic (token must unwrap the DEK).

QLabel *fieldLabel(const QString &text)
{
  auto *label = new QLabel(text);
  label->setFont(uiFont(12));
  QPalette palette;
  palette.setColor(QPalette::WindowText, theme().textSecondary);
  label->setPalette(palette);
  return label;
}

QLabel *caption(const QString &text)
{
  auto *label = new QLabel(text);
  label->setFont(uiFont(10, QFont::DemiBold));
  QPalette palette;
  palette.setColor(QPalette::WindowText, theme().textTertiary);
  label->setPalette(palette);
  return label;
}

QLabel *hint(const QString &text)
{
  auto *label = new QLabel(text);
  label->setWordWrap(true);
  label->setFont(uiFont(10));
  QPalette palette;
  palette.setColor(QPalette::WindowText, theme().textMuted);
  label->setPalette(palette);
  return label;
}

// .switch-row: copy column (strong + small) with a top rule, switch at right.
QWidget *switchRow(const QString &title, const QString &desc, SwitchButton *toggle, QWidget *parent)
{
  auto *row = new QWidget(parent);
  row->setAutoFillBackground(false);
  auto *layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 8, 0, 8);
  layout->setSpacing(14);
  auto *copy = new QWidget(row);
  auto *copyLayout = new QVBoxLayout(copy);
  copyLayout->setContentsMargins(0, 0, 0, 0);
  copyLayout->setSpacing(1);
  auto *strong = new QLabel(title, copy);
  strong->setFont(uiFont(12, QFont::DemiBold));
  QPalette strongPalette;
  strongPalette.setColor(QPalette::WindowText, theme().textPrimary);
  strong->setPalette(strongPalette);
  copyLayout->addWidget(strong);
  if (!desc.isEmpty()) {
    auto *small = new QLabel(desc, copy);
    small->setFont(uiFont(10));
    small->setWordWrap(true);
    QPalette smallPalette;
    smallPalette.setColor(QPalette::WindowText, theme().textTertiary);
    small->setPalette(smallPalette);
    copyLayout->addWidget(small);
  }
  layout->addWidget(copy, 1);
  toggle->setAccessibleName(title);
  if (!desc.isEmpty()) toggle->setAccessibleDescription(desc);
  layout->addWidget(toggle, 0, Qt::AlignVCenter);
  return row;
}

QPalette paletteWithColor(const QColor &color)
{
  QPalette palette;
  palette.setColor(QPalette::Window, color);
  palette.setColor(QPalette::Base, color);
  return palette;
}

// Rounded chip background (.permission-icon, .secret-tag).
// .secret-row: bordered container box, radius 7.
class SecretRowBox : public QWidget {
public:
  explicit SecretRowBox(QWidget *parent = nullptr) : QWidget(parent)
  {
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.border, 1));
    painter.setBrush(t.bgContainer);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
  }
};

class ChipBox : public QWidget {
public:
  ChipBox(const QColor &bg, int radius, QWidget *parent = nullptr) : QWidget(parent), radius_(radius)
  {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    bg_ = bg;
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(bg_);
    painter.drawRoundedRect(rect(), radius_, radius_);
  }

private:
  QColor bg_;
  int radius_ = 5;
};

// Minimal flow layout for the endpoint model chips (.chip-wrap flex-wrap).
class FlowLayout : public QLayout {
public:
  explicit FlowLayout(QWidget *parent = nullptr, int margin = 0, int hSpacing = 5, int vSpacing = 5)
      : QLayout(parent), hSpacing_(hSpacing), vSpacing_(vSpacing)
  {
    setContentsMargins(margin, margin, margin, margin);
  }
  ~FlowLayout() override
  {
    QLayoutItem *item;
    while ((item = takeAt(0))) delete item;
  }
  void addItem(QLayoutItem *item) override { items_.append(item); }
  int count() const override { return items_.size(); }
  QLayoutItem *itemAt(int index) const override { return items_.value(index); }
  QLayoutItem *takeAt(int index) override
  {
    if (index < 0 || index >= items_.size()) return nullptr;
    return items_.takeAt(index);
  }
  Qt::Orientations expandingDirections() const override { return {}; }
  void setGeometry(const QRect &rect) override
  {
    QLayout::setGeometry(rect);
    int x = rect.x();
    int y = rect.y();
    int lineHeight = 0;
    for (QLayoutItem *item : items_) {
      const QSize size = item->sizeHint();
      if (x + size.width() > rect.right() && lineHeight > 0) {
        x = rect.x();
        y += lineHeight + vSpacing_;
        lineHeight = 0;
      }
      item->setGeometry(QRect(QPoint(x, y), size));
      x += size.width() + hSpacing_;
      lineHeight = qMax(lineHeight, size.height());
    }
  }
  QSize sizeHint() const override
  {
    int width = 0;
    int height = 0;
    int lineWidth = 0;
    int lineHeight = 0;
    for (const QLayoutItem *item : items_) {
      const QSize size = item->sizeHint();
      lineWidth += size.width() + hSpacing_;
      if (lineWidth > 700 && lineHeight > 0) {
        width = qMax(width, lineWidth);
        height += lineHeight + vSpacing_;
        lineWidth = size.width() + hSpacing_;
        lineHeight = 0;
      }
      lineHeight = qMax(lineHeight, size.height());
    }
    width = qMax(width, lineWidth);
    const QMargins m = contentsMargins();
    return QSize(width + m.left() + m.right(), height + lineHeight + m.top() + m.bottom());
  }

private:
  QList<QLayoutItem *> items_;
  int hSpacing_ = 5;
  int vSpacing_ = 5;
};

// .model-chip: bordered pill button.
class ChipButton : public QAbstractButton {
public:
  explicit ChipButton(const QString &text, QWidget *parent = nullptr) : QAbstractButton(parent), text_(text)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
  }

  QSize sizeHint() const override
  {
    return QSize(QFontMetrics(uiFont(10)).horizontalAdvance(text_) + 16, 22);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(underMouse() ? t.primary : t.border, 1));
    painter.setBrush(underMouse() ? t.primarySoft : t.bgSubtle);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 11, 11);
    painter.setFont(uiFont(10));
    painter.setPen(underMouse() ? t.primary : t.textSecondary);
    painter.drawText(rect(), Qt::AlignCenter, text_);
  }

private:
  QString text_;
};

// .engine-card: selectable engine tile (2-col grid).
class EngineCardButton : public QAbstractButton {
public:
  EngineCardButton(const QString &iconName, const QString &title, const QString &desc, QWidget *parent = nullptr)
      : QAbstractButton(parent)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    repaintOnThemeChange(this);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(9);
    auto *icon = new QLabel(this);
    icon->setPixmap(iconPixmap(iconName, 15, theme().textTertiary, devicePixelRatioF()));
    icon->setFixedSize(15, 15);
    layout->addWidget(icon, 0, Qt::AlignTop);
    auto *copy = new QWidget(this);
    auto *copyLayout = new QVBoxLayout(copy);
    copyLayout->setContentsMargins(0, 0, 0, 0);
    copyLayout->setSpacing(1);
    auto *strong = new QLabel(title, copy);
    strong->setFont(uiFont(12, QFont::DemiBold));
    QPalette strongPalette;
    strongPalette.setColor(QPalette::WindowText, theme().textPrimary);
    strong->setPalette(strongPalette);
    auto *small = new QLabel(desc, copy);
    small->setFont(uiFont(11));
    small->setWordWrap(true);
    QPalette smallPalette;
    smallPalette.setColor(QPalette::WindowText, theme().textTertiary);
    small->setPalette(smallPalette);
    copyLayout->addWidget(strong);
    copyLayout->addWidget(small);
    layout->addWidget(copy, 1);
  }

  bool cardActive = false;

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(cardActive ? t.alpha(t.primary, 0.55) : t.border, 1));
    painter.setBrush(cardActive ? t.primarySofter : (underMouse() ? t.bgHover : Qt::transparent));
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
  }
};

// .permission-preset: selectable full-width access-level card (the DSH
// PermissionRow options, rendered as a radio list). Paints its own chrome so
// the whole row stays one button and the risk tone can follow the preset.
class PermissionPresetCard : public QAbstractButton {
public:
  explicit PermissionPresetCard(PermissionPreset preset, QWidget *parent = nullptr)
      : QAbstractButton(parent), preset_(preset)
  {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setMinimumHeight(62);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
    connect(this, &QAbstractButton::toggled, this, [this](bool) { update(); });
  }

  PermissionPreset preset() const { return preset_; }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool active = isChecked();
    const bool risk = preset_ == PermissionPreset::FullAccess;
    const QColor accent = risk ? t.danger : t.primary;
    painter.setPen(QPen(active ? t.alpha(accent, 0.55) : t.border, 1));
    painter.setBrush(active ? (risk ? t.dangerSoft : t.primarySofter)
                            : (underMouse() ? t.bgHover : QColor(Qt::transparent)));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);

    const QRectF chip(12, (height() - 28) / 2.0, 28, 28);
    painter.setPen(Qt::NoPen);
    painter.setBrush(risk ? t.alpha(t.danger, 0.16) : t.bgMuted);
    painter.drawRoundedRect(chip, 7, 7);
    const QString icon = preset_ == PermissionPreset::ReadOnly
        ? QStringLiteral("eye")
        : preset_ == PermissionPreset::WorkspaceWrite ? QStringLiteral("edit")
                                                      : QStringLiteral("alert");
    paintIcon(painter, icon, chip.adjusted(7, 7, -7, -7),
              risk ? t.danger : (active ? accent : t.textSecondary));

    const qreal textX = chip.right() + 12;
    painter.setFont(uiFont(12, QFont::DemiBold));
    painter.setPen(t.textPrimary);
    painter.drawText(QRectF(textX, 10, width() - textX - 42, 18),
                     Qt::AlignVCenter | Qt::AlignLeft, presetLabel(preset_));
    painter.setFont(uiFont(10));
    painter.setPen(t.textTertiary);
    painter.drawText(QRectF(textX, 29, width() - textX - 42, 26),
                     Qt::TextWordWrap | Qt::AlignTop | Qt::AlignLeft,
                     presetDescription(preset_));

    const QRectF ring(width() - 30, height() / 2.0 - 8, 16, 16);
    painter.setPen(QPen(active ? accent : t.borderStrong, 1.2));
    painter.setBrush(active ? accent : QBrush(Qt::NoBrush));
    painter.drawEllipse(ring);
    if (active) {
      // Crisp tick inside the filled radio (the 16px glyph icon was too small
      // to read at this size).
      painter.setPen(QPen(risk ? QColor(255, 255, 255) : t.primaryFg, 1.6, Qt::SolidLine,
                          Qt::RoundCap, Qt::RoundJoin));
      painter.setBrush(Qt::NoBrush);
      QPainterPath tick;
      tick.moveTo(ring.left() + 4.2, ring.center().y() + 0.2);
      tick.lineTo(ring.center().x() - 0.6, ring.bottom() - 4.2);
      tick.lineTo(ring.right() - 3.8, ring.top() + 4.2);
      painter.drawPath(tick);
    }
  }

private:
  PermissionPreset preset_;
};

void styleField(QWidget *widget)
{
  widget->setFont(hig::font(hig::TextStyle::Body));
  QPalette palette = widget->palette();
  palette.setColor(QPalette::Base, theme().bgSubtle);
  palette.setColor(QPalette::Text, theme().textPrimary);
  palette.setColor(QPalette::Button, theme().bgSubtle);
  palette.setColor(QPalette::ButtonText, theme().textPrimary);
  palette.setColor(QPalette::WindowText, theme().textPrimary);
  widget->setPalette(palette);
}

// Section card: rounded container that groups a heading + fields.
class SectionCard : public QWidget {
public:
  explicit SectionCard(QWidget *parent = nullptr) : QWidget(parent)
  {
    setAutoFillBackground(false);
    repaintOnThemeChange(this);
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(t.border, 1));
    painter.setBrush(t.bgContainer);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
  }
};

// sectionCard: a SectionCard with an inner VBoxLayout ready for heading + fields.
QWidget *sectionCard(QWidget *parent)
{
  auto *card = new SectionCard(parent);
  auto *layout = new QVBoxLayout(card);
  layout->setContentsMargins(16, 14, 16, 16);
  layout->setSpacing(10);
  return card;
}

QWidget *pageShell(QVBoxLayout **layoutOut)
{
  auto *page = new QWidget;
  auto *layout = new QVBoxLayout(page);
  layout->setContentsMargins(24, 16, 24, 16);
  layout->setSpacing(10);
  *layoutOut = layout;
  return page;
}

QFormLayout *form(QVBoxLayout *layout)
{
  auto *formLayout = new QFormLayout;
  formLayout->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  formLayout->setFormAlignment(Qt::AlignTop);
  formLayout->setHorizontalSpacing(20);
  formLayout->setVerticalSpacing(11);
  layout->addLayout(formLayout);
  return formLayout;
}

QWidget *sectionHead(const QString &title, const QString &subtitle)
{
  auto *widget = new QWidget;
  auto *layout = new QVBoxLayout(widget);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(2);
  auto *head = new QLabel(title, widget);
  head->setFont(hig::font(hig::TextStyle::Headline));
  QPalette headPalette;
  headPalette.setColor(QPalette::WindowText, theme().textPrimary);
  head->setPalette(headPalette);
  auto *copy = new QLabel(subtitle, widget);
  copy->setWordWrap(true);
  copy->setFont(uiFont(10));
  QPalette copyPalette;
  copyPalette.setColor(QPalette::WindowText, theme().textTertiary);
  copy->setPalette(copyPalette);
  layout->addWidget(head);
  if (!subtitle.isEmpty()) layout->addWidget(copy);
  return widget;
}

// settings.js theme-card: a 3-colour swatch, the theme name and its hint.
class ThemeCard : public QAbstractButton {
public:
  ThemeCard(const QString &id, const QString &name, const QString &hint, const QColor &bg,
            const QColor &accent, const QColor &surface, QWidget *parent = nullptr)
      : QAbstractButton(parent), id_(id), name_(name), hint_(hint), bg_(bg), accent_(accent),
        surface_(surface)
  {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setMinimumHeight(68);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    repaintOnThemeChange(this);
  }
  QString id() const { return id_; }
  void setChosen(bool chosen) { chosen_ = chosen; update(); }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    painter.setPen(QPen(chosen_ ? t.primary : (underMouse() ? t.borderStrong : t.borderTertiary), 1));
    painter.setBrush(chosen_ ? t.primarySofter : t.bgContainer);
    painter.drawRoundedRect(rect().adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
    const QRectF swatch(6, 6, width() - 12, 28);
    QPainterPath clip;
    clip.addRoundedRect(swatch, 4, 4);
    painter.save();
    painter.setClipPath(clip);
    painter.fillRect(QRectF(swatch.left(), swatch.top(), swatch.width() * 0.62, swatch.height()), accent_);
    painter.fillRect(QRectF(swatch.left() + swatch.width() * 0.62, swatch.top(),
                            swatch.width() * 0.38, swatch.height()), bg_);
    painter.fillRect(QRectF(swatch.left(), swatch.bottom() - 5, swatch.width(), 5), surface_);
    painter.restore();
    painter.setFont(uiFont(11, QFont::DemiBold));
    painter.setPen(t.textPrimary);
    painter.drawText(QRectF(8, 36, width() - 16, 14), Qt::AlignVCenter | Qt::AlignLeft, name_);
    painter.setFont(uiFont(10));
    painter.setPen(t.textTertiary);
    painter.drawText(QRectF(8, 50, width() - 16, 12), Qt::AlignVCenter | Qt::AlignLeft,
                     QFontMetrics(uiFont(10)).elidedText(hint_, Qt::ElideRight, width() - 18));
  }

private:
  QString id_;
  QString name_;
  QString hint_;
  QColor bg_;
  QColor accent_;
  QColor surface_;
  bool chosen_ = false;
};

} // namespace

class ThemePicker : public QWidget {
public:
  explicit ThemePicker(const QString &current, QWidget *parent = nullptr) : QWidget(parent)
  {
    struct Entry { QString id; QString name; QString hint; QString bg; QString accent; QString surface; };
    // Only the two house themes: charcoal + void violet (dark) and its
    // light-violet counterpart. Legacy theme ids still resolve in
    // Theme::byName and migrate on settings load.
    const QVector<Entry> entries{
        {QStringLiteral("quantum-light"), QStringLiteral("Sage light"), QStringLiteral("Parchment & muted sage"), QStringLiteral("#f3f4f0"), QStringLiteral("#567559"), QStringLiteral("#dce5dc")},
        {QStringLiteral("quantum-dark"), QStringLiteral("Sage dark"), QStringLiteral("Slate & muted sage"), QStringLiteral("#22272a"), QStringLiteral("#a4bc7d"), QStringLiteral("#334037")},
        {QStringLiteral("charcoal-light"), QStringLiteral("Charcoal light"), QStringLiteral("Charcoal & muted white"), QStringLiteral("#f8f8f8"), QStringLiteral("#000000"), QStringLiteral("#f0f0f0")},
        {QStringLiteral("charcoal-dark"), QStringLiteral("Charcoal dark"), QStringLiteral("Charcoal & muted black"), QStringLiteral("#161616"), QStringLiteral("#ffffff"), QStringLiteral("#232323")},
    };
    chosen_ = current.isEmpty() ? QStringLiteral("charcoal-dark") : current;
    auto *grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(7);
    int index = 0;
    for (const Entry &entry : entries) {
      auto *card = new ThemeCard(entry.id, entry.name, entry.hint, QColor(entry.bg),
                                 QColor(entry.accent), QColor(entry.surface), this);
      card->setChosen(entry.id == chosen_);
      connect(card, &QAbstractButton::clicked, this, [this, id = entry.id] { choose(id); });
      grid->addWidget(card, index / 4, index % 4);
      cards_.append(card);
      ++index;
    }
  }

  QString current() const { return chosen_; }
  std::function<void(const QString &)> onChanged;

private:
  void choose(const QString &id)
  {
    chosen_ = id;
    for (ThemeCard *card : cards_) card->setChosen(card->id() == chosen_);
    if (onChanged) onChanged(chosen_);
  }

  QVector<ThemeCard *> cards_;
  QString chosen_;
};

SettingsDialog::SettingsDialog(AppSettings *settings, const QString &apiKey, QWidget *parent,
                               const QString &workspaceRoot)
    : QWidget(parent), draft_(*settings), apiKey_(apiKey), workspaceRoot_(workspaceRoot)
{
  setFocusPolicy(Qt::StrongFocus);
  setAttribute(Qt::WA_StyledBackground, false);
  repaintOnThemeChange(this);

  card_ = new QWidget(this);
  card_->setAutoFillBackground(false);
  auto *outer = new QVBoxLayout(card_);
  outer->setContentsMargins(0, 0, 0, 0);
  outer->setSpacing(0);

  auto *head = new QWidget(card_);
  head->setFixedHeight(60);
  auto *headLayout = new QHBoxLayout(head);
  headLayout->setContentsMargins(20, 13, 10, 10);
  auto *headCopy = new QWidget(head);
  auto *headCopyLayout = new QVBoxLayout(headCopy);
  headCopyLayout->setContentsMargins(0, 0, 0, 0);
  headCopyLayout->setSpacing(2);
  auto *title = new QLabel(QStringLiteral("Settings"), headCopy);
  title->setFont(hig::font(hig::TextStyle::Headline));
  headCopyLayout->addWidget(title);
  auto *subtitle = new QLabel(
      QStringLiteral("Everything runs locally. Only your configured model endpoint receives prompts."),
      headCopy);
  subtitle->setFont(hig::font(hig::TextStyle::Subheadline));
  QPalette subtitlePalette;
  subtitlePalette.setColor(QPalette::WindowText, theme().textTertiary);
  subtitle->setPalette(subtitlePalette);
  headCopyLayout->addWidget(subtitle);
  headLayout->addWidget(headCopy, 1);
  auto *close = new IconButton(QStringLiteral("close"), 13, head);
  close->setFixedSize(24, 24);
  connect(close, &QAbstractButton::clicked, this, [this] { requestClose(); });
  headLayout->addWidget(close, 0, Qt::AlignTop);
  outer->addWidget(head);

  auto *body = new QWidget(card_);
  auto *bodyLayout = new QHBoxLayout(body);
  bodyLayout->setContentsMargins(0, 0, 0, 0);
  bodyLayout->setSpacing(0);

  auto *navColumn = new QWidget(body);
  navColumn->setFixedWidth(174);
  auto *navColumnLayout = new QVBoxLayout(navColumn);
  navColumnLayout->setContentsMargins(8, 10, 8, 8);
  navColumnLayout->setSpacing(2);
  search_ = new QLineEdit(navColumn);
  search_->setPlaceholderText(QStringLiteral("Search settings…"));
  search_->setClearButtonEnabled(true);
  search_->setFont(hig::font(hig::TextStyle::Subheadline));
  styleField(search_);
  {
    QPalette searchPalette = search_->palette();
    searchPalette.setColor(QPalette::Base, theme().bgContainer);
    search_->setPalette(searchPalette);
  }
  search_->installEventFilter(this);
  navColumnLayout->addWidget(search_);
  navColumnLayout->addSpacing(4);
  searchEmpty_ = new QLabel(QStringLiteral("No matching settings"), navColumn);
  searchEmpty_->setFont(uiFont(10));
  searchEmpty_->setWordWrap(true);
  {
    QPalette emptyPalette = searchEmpty_->palette();
    emptyPalette.setColor(QPalette::WindowText, theme().textMuted);
    searchEmpty_->setPalette(emptyPalette);
  }
  searchEmpty_->hide();
  navColumnLayout->addWidget(searchEmpty_);
  nav_ = new QListWidget(navColumn);
  nav_->setCursor(Qt::PointingHandCursor);
  nav_->viewport()->setCursor(Qt::PointingHandCursor);
  nav_->setFrameShape(QFrame::NoFrame);
  nav_->setFont(hig::font(hig::TextStyle::Body));
  nav_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  nav_->viewport()->setAutoFillBackground(false);
  QPalette navPalette = nav_->palette();
  navPalette.setColor(QPalette::Base, Qt::transparent);
  navPalette.setColor(QPalette::Text, theme().textSecondary);
  navPalette.setColor(QPalette::Highlight, theme().bgContainer);
  navPalette.setColor(QPalette::HighlightedText, theme().textPrimary);
  nav_->setPalette(navPalette);
  // settings.js TABS with their icons.
  const QVector<QPair<QString, QString>> tabs{
      {QStringLiteral("sliders"), QStringLiteral("General")},
      {QStringLiteral("cpu"), QStringLiteral("Models & provider")},
      {QStringLiteral("shield"), QStringLiteral("Permissions")},
      {QStringLiteral("lock"), QStringLiteral("Secrets")},
      {QStringLiteral("plug"), QStringLiteral("MCP servers")},
      {QStringLiteral("bot"), QStringLiteral("Agents")},
      {QStringLiteral("user"), QStringLiteral("Account")},
      {QStringLiteral("info"), QStringLiteral("About")},
  };
  for (const auto &tab : tabs) {
    auto *item = new QListWidgetItem(QIcon(iconPixmap(tab.first, 14, theme().textTertiary)),
                                     tab.second, nav_);
    item->setSizeHint(QSize(0, 30));
  }
  navColumnLayout->addWidget(nav_, 1);
  bodyLayout->addWidget(navColumn);

  stack_ = new QStackedWidget(body);
  const auto addPage = [this](QWidget *page) {
    auto *scroll = new QScrollArea(stack_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBar(new SlimScrollBar(Qt::Vertical));
    scroll->viewport()->setAutoFillBackground(false);
    QPalette palette = scroll->palette();
    palette.setColor(QPalette::Base, Qt::transparent);
    scroll->setPalette(palette);
    scroll->setWidget(page);
    stack_->addWidget(scroll);
  };
  addPage(buildGeneralPage());
  addPage(buildModelsPage());
  addPage(buildPermissionsPage());
  addPage(buildSecretsPage());
  addPage(buildMcpPage());
  addPage(buildAgentsPage());
  addPage(buildAccountPage());
  addPage(buildAboutPage());
  bodyLayout->addWidget(stack_, 1);
  connect(nav_, &QListWidget::currentRowChanged, stack_, &QStackedWidget::setCurrentIndex);
  nav_->setCurrentRow(0);
  outer->addWidget(body, 1);

  indexPageKeywords();
  connect(search_, &QLineEdit::textChanged, this, [this](const QString &query) { filterNav(query); });
  const auto addShortcut = [this](const QKeySequence &sequence, const std::function<void()> &handler) {
    auto *shortcut = new QShortcut(sequence, this);
    shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(shortcut, &QShortcut::activated, this, handler);
  };
  addShortcut(QKeySequence::Find, [this] {
    if (!search_) return;
    search_->setFocus();
    search_->selectAll();
  });
  addShortcut(QKeySequence(Qt::CTRL | Qt::Key_Tab), [this] { cycleTab(1); });
  addShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), [this] { cycleTab(-1); });
  addShortcut(QKeySequence::Save, [this] {
    if (saveButton_ && saveButton_->isEnabled()) emit saved();
  });

  auto *footer = new QWidget(card_);
  footer->setFixedHeight(44);
  auto *footerLayout = new QHBoxLayout(footer);
  footerLayout->setContentsMargins(12, 6, 12, 8);
  dirtyLabel_ = new QLabel(QStringLiteral("Unsaved changes"), footer);
  dirtyLabel_->setFont(uiFont(10));
  {
    QPalette palette = dirtyLabel_->palette();
    palette.setColor(QPalette::WindowText, theme().textTertiary);
    dirtyLabel_->setPalette(palette);
  }
  dirtyLabel_->hide();
  footerLayout->addWidget(dirtyLabel_);
  footerLayout->addStretch(1);
  auto *cancel = new QPushButton(QStringLiteral("Cancel"), footer);
  connect(cancel, &QPushButton::clicked, this, [this] { requestClose(); });
  footerLayout->addWidget(cancel);
  saveButton_ = new QPushButton(QStringLiteral("Save changes"), footer);
  saveButton_->setDefault(true);
  connect(saveButton_, &QPushButton::clicked, this, [this] { emit saved(); });
  footerLayout->addWidget(saveButton_);
  outer->addWidget(footer);

  const auto watch = [this](QObject *object) {
    if (auto *edit = qobject_cast<QLineEdit *>(object)) {
      if (edit == search_ || edit == secretNameEdit_ || edit == secretValueEdit_) return;
      connect(edit, &QLineEdit::textChanged, this, [this] { updateDirtyState(); });
    } else if (auto *combo = qobject_cast<QComboBox *>(object)) {
      connect(combo, &QComboBox::currentIndexChanged, this, [this] { updateDirtyState(); });
    } else if (auto *slider = qobject_cast<QSlider *>(object)) {
      connect(slider, &QSlider::valueChanged, this, [this] { updateDirtyState(); });
    } else if (auto *spin = qobject_cast<QSpinBox *>(object)) {
      connect(spin, &QSpinBox::valueChanged, this, [this] { updateDirtyState(); });
    } else if (auto *plain = qobject_cast<QPlainTextEdit *>(object)) {
      if (plain == roleEditor_) return;
      connect(plain, &QPlainTextEdit::textChanged, this, [this] { updateDirtyState(); });
    } else if (auto *text = qobject_cast<QTextEdit *>(object)) {
      connect(text, &QTextEdit::textChanged, this, [this] { updateDirtyState(); });
    } else if (auto *button = qobject_cast<QAbstractButton *>(object)) {
      if (!button->isCheckable()) return;
      connect(button, &QAbstractButton::toggled, this, [this] { updateDirtyState(); });
    }
  };
  for (QObject *object : findChildren<QObject *>()) watch(object);

  baseline_ = snapshotValues();
  baselineSpecial_ = specialState();
  updateDirtyState();
}

QRectF SettingsDialog::cardRect() const
{
  const qreal width = qMin<qreal>(1000, this->width() - 60);
  const qreal height = qMin<qreal>(760, this->height() - 60);
  return QRectF((this->width() - width) / 2.0, (this->height() - height) / 2.0, width, height);
}

void SettingsDialog::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  if (card_) card_->setGeometry(cardRect().toRect());
}

void SettingsDialog::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  fadeIn(this, 220); // modal-in
}

void SettingsDialog::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  painter.fillRect(rect(), QColor(0, 0, 0, 102));
  const QRectF card = cardRect();
  painter.setPen(QPen(t.border, 1));
  painter.setBrush(t.bgLayout);
  painter.drawRoundedRect(card, 12, 12);

  painter.setPen(QPen(t.borderTertiary, 1));
  painter.drawLine(QPointF(card.left(), card.top() + 60), QPointF(card.right(), card.top() + 60));
  painter.drawLine(QPointF(card.left(), card.bottom() - 44), QPointF(card.right(), card.bottom() - 44));
  painter.drawLine(QPointF(card.left() + 174, card.top() + 60),
                   QPointF(card.left() + 174, card.bottom() - 44));
  painter.fillRect(QRectF(card.left() + 1, card.top() + 60, 173, card.height() - 104), t.bgSubtle);
  painter.fillRect(QRectF(card.left() + 1, card.bottom() - 43, card.width() - 2, 42), t.bgSubtle);
}

void SettingsDialog::mousePressEvent(QMouseEvent *event)
{
  if (!cardRect().contains(event->position())) {
    requestClose();
    return;
  }
  QWidget::mousePressEvent(event);
}

void SettingsDialog::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_Escape) {
    requestClose();
    return;
  }
  QWidget::keyPressEvent(event);
}

// Search box: Down/Return hand focus to the section list.
bool SettingsDialog::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == search_ && event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->key() == Qt::Key_Down || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
      if (nav_) nav_->setFocus();
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

void SettingsDialog::indexPageKeywords()
{
  pageKeywords_.clear();
  if (!stack_ || !nav_) return;
  for (int row = 0; row < stack_->count(); ++row) {
    auto *scroll = qobject_cast<QScrollArea *>(stack_->widget(row));
    QWidget *page = scroll ? scroll->widget() : stack_->widget(row);
    QStringList words;
    if (page) {
      for (QLabel *label : page->findChildren<QLabel *>()) {
        const QString text = label->text();
        words << (text.contains(QLatin1Char('<'))
                      ? QTextDocumentFragment::fromHtml(text).toPlainText()
                      : text);
      }
      for (QLineEdit *edit : page->findChildren<QLineEdit *>()) words << edit->placeholderText();
      for (QComboBox *combo : page->findChildren<QComboBox *>()) {
        for (int i = 0; i < combo->count(); ++i) words << combo->itemText(i);
      }
      for (QPushButton *button : page->findChildren<QPushButton *>()) words << button->text();
      // Custom-painted controls (permission preset cards) carry their copy as
      // accessible text rather than child labels.
      for (QAbstractButton *button : page->findChildren<QAbstractButton *>()) {
        if (!button->accessibleName().isEmpty()) words << button->accessibleName();
      }
      for (QPlainTextEdit *edit : page->findChildren<QPlainTextEdit *>()) words << edit->placeholderText();
      for (QTextEdit *edit : page->findChildren<QTextEdit *>()) words << edit->placeholderText();
    }
    pageKeywords_ << words.join(QLatin1Char(' ')).toLower();
  }
}

void SettingsDialog::filterNav(const QString &query)
{
  if (!nav_) return;
  const QStringList tokens = query.trimmed().toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
  int firstVisible = -1;
  for (int row = 0; row < nav_->count(); ++row) {
    QListWidgetItem *item = nav_->item(row);
    const QString haystack =
        item->text().toLower() + QLatin1Char(' ') + pageKeywords_.value(row);
    bool match = true;
    for (const QString &token : tokens) {
      if (!haystack.contains(token)) {
        match = false;
        break;
      }
    }
    item->setHidden(!match);
    if (match && firstVisible < 0) firstVisible = row;
  }
  if (searchEmpty_) searchEmpty_->setVisible(firstVisible < 0);
  if (firstVisible >= 0
      && (nav_->currentRow() < 0 || nav_->item(nav_->currentRow())->isHidden())) {
    nav_->setCurrentRow(firstVisible);
  }
}

void SettingsDialog::cycleTab(int step)
{
  if (!nav_ || nav_->count() == 0) return;
  const int count = nav_->count();
  int row = nav_->currentRow();
  for (int i = 0; i < count; ++i) {
    row = (row + step + count) % count;
    if (!nav_->item(row)->isHidden()) {
      nav_->setCurrentRow(row);
      break;
    }
  }
}

// Cancel/Esc/backdrop/close: confirm before throwing away edits.
void SettingsDialog::requestClose()
{
  if (!confirmDiscard()) return;
  emit cancelled();
}

bool SettingsDialog::confirmDiscard()
{
  if (!isDirty()) return true;
  return QMessageBox::question(this, QStringLiteral("Discard changes?"),
                               QStringLiteral("Your settings changes haven't been saved. Discard them?"),
                               QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel)
      == QMessageBox::Discard;
}

QHash<const QObject *, QVariant> SettingsDialog::snapshotValues() const
{
  QHash<const QObject *, QVariant> values;
  const auto skip = [this](const QObject *object) {
    return object == search_ || object == secretNameEdit_ || object == secretValueEdit_
        || object == roleEditor_;
  };
  for (QLineEdit *edit : findChildren<QLineEdit *>()) {
    if (skip(edit) || qobject_cast<QAbstractSpinBox *>(edit->parentWidget())) continue;
    values.insert(edit, edit->text());
  }
  for (QComboBox *combo : findChildren<QComboBox *>()) values.insert(combo, combo->currentIndex());
  for (QSlider *slider : findChildren<QSlider *>()) values.insert(slider, slider->value());
  for (QSpinBox *spin : findChildren<QSpinBox *>()) values.insert(spin, spin->value());
  for (QTextEdit *text : findChildren<QTextEdit *>()) values.insert(text, text->toPlainText());
  for (QPlainTextEdit *text : findChildren<QPlainTextEdit *>()) {
    if (text == roleEditor_) continue;
    values.insert(text, text->toPlainText());
  }
  for (QAbstractButton *button : findChildren<QAbstractButton *>()) {
    if (button->isCheckable()) values.insert(button, button->isChecked());
  }
  return values;
}

QString SettingsDialog::specialState() const
{
  QStringList drafts;
  for (auto it = secretDraft_.constBegin(); it != secretDraft_.constEnd(); ++it)
    drafts << it.key() + QLatin1Char('=') + it.value();
  drafts.sort();
  QStringList removed(secretRemoved_.constBegin(), secretRemoved_.constEnd());
  removed.sort();
  return QStringList{
             activeEngine_,
             themePicker_ ? themePicker_->current() : QString(),
             keyCleared_ ? QStringLiteral("cleared") : QString(),
             draft_.signedIn ? QStringLiteral("in") : QStringLiteral("out"),
             draft_.profileName,
             draft_.profileEmail,
             drafts.join(QLatin1Char('\n')),
             removed.join(QLatin1Char('\n')),
         }
      .join(QChar(0x1f));
}

bool SettingsDialog::isDirty() const
{
  if (baseline_.isEmpty() && baselineSpecial_.isEmpty()) return false;
  const QHash<const QObject *, QVariant> current = snapshotValues();
  for (auto it = baseline_.constBegin(); it != baseline_.constEnd(); ++it) {
    if (current.value(it.key()) != it.value()) return true;
  }
  return specialState() != baselineSpecial_;
}

void SettingsDialog::updateDirtyState()
{
  if (!saveButton_) return;
  const bool dirty = isDirty();
  saveButton_->setEnabled(dirty);
  if (dirtyLabel_) dirtyLabel_->setVisible(dirty);
}

// ------------------------------------------------------------------- pages
QWidget *SettingsDialog::buildGeneralPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);

  // settings.js General tab: Profile, Appearance, Workspace.

  // Profile card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("Profile"),
                                      QStringLiteral("Shown on tasks and comments.")));
    QFormLayout *profile = form(cardLayout);
    // Identity comes from the website (Google) sign-in: shown read-only.
    profileName_ = new QLabel(draft_.profileName.isEmpty() ? QStringLiteral("Not signed in")
                                                          : draft_.profileName,
                              page);
    profileName_->setFont(uiFont(12));
    profileName_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    {
      QPalette palette = profileName_->palette();
      palette.setColor(QPalette::WindowText, theme().textPrimary);
      profileName_->setPalette(palette);
    }
    profile->addRow(fieldLabel(QStringLiteral("Display name")), profileName_);
    profileEmail_ = new QLabel(draft_.profileEmail.isEmpty() ? QStringLiteral("Not signed in")
                                                            : draft_.profileEmail,
                                page);
    profileEmail_->setFont(uiFont(12));
    profileEmail_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    {
      QPalette palette = profileEmail_->palette();
      palette.setColor(QPalette::WindowText, theme().textPrimary);
      profileEmail_->setPalette(palette);
    }
    profile->addRow(fieldLabel(QStringLiteral("Email")), profileEmail_);
    layout->addWidget(card);
  }

  // Appearance card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("Appearance"),
                                      QStringLiteral("Theme, density and typography.")));
    themePicker_ = new ThemePicker(draft_.theme, page);
    themeChoice_ = draft_.theme;
    themePicker_->onChanged = [this](const QString &id) {
      themeChoice_ = id;
      ThemeManager::instance().setTheme(id);
      updateDirtyState();
    };
    cardLayout->addWidget(themePicker_);
    QFormLayout *appearance = form(cardLayout);
    fontSize_ = new QSlider(Qt::Horizontal, page);
    fontSize_->setRange(11, 20);
    fontSize_->setSingleStep(1);
    fontSize_->setValue(draft_.fontSize);
    auto *fontSizeHost = new QWidget(page);
    auto *fontSizeLayout = new QHBoxLayout(fontSizeHost);
    fontSizeLayout->setContentsMargins(0, 0, 0, 0);
    fontSizeLayout->setSpacing(8);
    auto *fontSizeValue = new QLabel(QStringLiteral("%1px").arg(draft_.fontSize), fontSizeHost);
    fontSizeValue->setFont(uiFont(11));
    QPalette fontPalette;
    fontPalette.setColor(QPalette::WindowText, theme().textSecondary);
    fontSizeValue->setPalette(fontPalette);
    fontSizeLayout->addWidget(fontSize_, 1);
    fontSizeLayout->addWidget(fontSizeValue);
    connect(fontSize_, &QSlider::valueChanged, fontSizeValue, [fontSizeValue](int value) {
      fontSizeValue->setText(QStringLiteral("%1px").arg(value));
    });
    appearance->addRow(fieldLabel(QStringLiteral("Interface scale")), fontSizeHost);

    uiScale_ = new QComboBox(page);
    // 0 = automatic: fit the interface to the screen (system scale included).
    uiScale_->addItem(QStringLiteral("Automatic (%1%)")
                        .arg(metrics::automaticUiScaleForScreen(QGuiApplication::primaryScreen())), 0);
    for (int percent = 80; percent <= 200; percent += 10) {
      uiScale_->addItem(QStringLiteral("%1%").arg(percent), percent);
    }
    uiScale_->setCurrentIndex(qMax(0, uiScale_->findData(draft_.uiScale)));
    uiScale_->setToolTip(QStringLiteral("Zooms the whole interface (text, icons, spacing). Automatic fits it "
                                       "to your screen size and system scale. Applies after restarting LazyCoder."));
    styleField(uiScale_);
    appearance->addRow(fieldLabel(QStringLiteral("UI scale")), uiScale_);

    density_ = new QComboBox(page);
    density_->addItem(QStringLiteral("Comfortable"), QStringLiteral("comfortable"));
    density_->addItem(QStringLiteral("Compact"), QStringLiteral("compact"));
    density_->setCurrentIndex(density_->findData(draft_.uiDensity) < 0 ? 0
                                                                        : density_->findData(draft_.uiDensity));
    styleField(density_);
    appearance->addRow(fieldLabel(QStringLiteral("Density")), density_);

    sendKey_ = new QComboBox(page);
    sendKey_->addItems({QStringLiteral("Enter"), QStringLiteral("Ctrl / ⌘ + Enter")});
    sendKey_->setCurrentIndex(draft_.sendKey == QStringLiteral("mod-enter") ? 1 : 0);
    styleField(sendKey_);
    appearance->addRow(fieldLabel(QStringLiteral("Send message with")), sendKey_);

    animations_ = new SwitchButton(page);
    animations_->initChecked(draft_.animations);
    appearance->addRow(switchRow(QStringLiteral("Animations"),
                                 QStringLiteral("Reduce if motion feels distracting"), animations_, page));
    layout->addWidget(card);
  }

  // Workspace card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("Workspace"),
                                      QStringLiteral("Where tasks and chat history are kept.")));
    QFormLayout *workspace = form(cardLayout);
    sidebarWidth_ = new QSlider(Qt::Horizontal, page);
    sidebarWidth_->setRange(264, 420);
    sidebarWidth_->setSingleStep(4);
    sidebarWidth_->setValue(draft_.sidebarWidth);
    auto *sidebarHost = new QWidget(page);
    auto *sidebarLayout = new QHBoxLayout(sidebarHost);
    sidebarLayout->setContentsMargins(0, 0, 0, 0);
    sidebarLayout->setSpacing(8);
    auto *sidebarValue = new QLabel(QStringLiteral("%1px").arg(draft_.sidebarWidth), sidebarHost);
    sidebarValue->setFont(uiFont(11));
    QPalette sidebarPalette;
    sidebarPalette.setColor(QPalette::WindowText, theme().textSecondary);
    sidebarValue->setPalette(sidebarPalette);
    sidebarLayout->addWidget(sidebarWidth_, 1);
    sidebarLayout->addWidget(sidebarValue);
    connect(sidebarWidth_, &QSlider::valueChanged, sidebarValue, [sidebarValue](int value) {
      sidebarValue->setText(QStringLiteral("%1px").arg(value));
    });
    workspace->addRow(fieldLabel(QStringLiteral("Sidebar width")), sidebarHost);

    language_ = new QComboBox(page);
    language_->addItem(QStringLiteral("English"), QStringLiteral("en"));
    language_->addItem(QStringLiteral("हिन्दी"), QStringLiteral("hi"));
    language_->addItem(QStringLiteral("日本語"), QStringLiteral("ja"));
    language_->addItem(QStringLiteral("中文"), QStringLiteral("zh"));
    const int languageIndex = language_->findData(draft_.language);
    language_->setCurrentIndex(languageIndex < 0 ? 0 : languageIndex);
    styleField(language_);
    workspace->addRow(fieldLabel(QStringLiteral("Language")), language_);

    // (No update-manifest field: the update endpoint is fixed internally.)
    layout->addWidget(card);
  }

  // Notifications card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("Notifications"),
                                      QStringLiteral("Optional desktop alerts when a long task finishes.")));
    notifications_ = new SwitchButton(page);
    notifications_->initChecked(draft_.notifications);
    cardLayout->addWidget(switchRow(QStringLiteral("Task complete notifications"),
                                    QStringLiteral("Uses the operating system notification centre."),
                                    notifications_, page));
    layout->addWidget(card);
  }

  layout->addStretch(1);
  return page;
}

QWidget *SettingsDialog::buildModelsPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);

  // Row helpers shared by every card on this page (provider, engine,
  // generation). Kept at function scope so each card block can use them.
  const auto makeEyeButton = [this, page](QLineEdit *target) {
    auto *eye = new QPushButton(page);
    eye->setFlat(true);
    eye->setFixedSize(26, 26);
    eye->setCursor(Qt::PointingHandCursor);
    eye->setToolTip(QStringLiteral("Show key"));
    eye->setAccessibleName(QStringLiteral("Show key"));
    eye->setIcon(QIcon(iconPixmap(QStringLiteral("eye"), 13, theme().textTertiary, devicePixelRatioF())));
    connect(eye, &QPushButton::clicked, this, [eye, target] {
      const bool showing = target->echoMode() == QLineEdit::Password;
      target->setEchoMode(showing ? QLineEdit::Normal : QLineEdit::Password);
      eye->setAccessibleName(showing ? QStringLiteral("Hide key") : QStringLiteral("Show key"));
      eye->setToolTip(showing ? QStringLiteral("Hide key") : QStringLiteral("Show key"));
      eye->setIcon(QIcon(iconPixmap(QStringLiteral("eye"), 13,
                                    showing ? theme().primary : theme().textTertiary, eye->devicePixelRatioF())));
    });
    return eye;
  };
  const auto keyFieldRow = [this, makeEyeButton](QLineEdit *edit) {
    auto *host = new QWidget(this);
    auto *hostLayout = new QHBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(4);
    hostLayout->addWidget(edit, 1);
    hostLayout->addWidget(makeEyeButton(edit), 0, Qt::AlignVCenter);
    return host;
  };
  const auto twoFieldRow = [page](const QString &labelA, QWidget *widgetA, const QString &labelB,
                                  QWidget *widgetB) {
    auto *host = new QWidget(page);
    auto *hostLayout = new QHBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(14);
    const auto column = [host](const QString &label, QWidget *widget) {
      auto *col = new QWidget(host);
      auto *colLayout = new QVBoxLayout(col);
      colLayout->setContentsMargins(0, 0, 0, 0);
      colLayout->setSpacing(6);
      colLayout->addWidget(fieldLabel(label));
      colLayout->addWidget(widget);
      return col;
    };
    hostLayout->addWidget(column(labelA, widgetA), 1);
    hostLayout->addWidget(column(labelB, widgetB), 1);
    return host;
  };

  // settings.js Models tab: Provider, Agent engine, Generation.

  // Provider card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("Provider"),
                                      QStringLiteral("Any OpenAI-compatible chat completions endpoint.")));
    QFormLayout *formLayout = form(cardLayout);

    struct Preset { QString id; QString label; QString url; QString model; };
    static const QVector<Preset> presets{
        {QStringLiteral("openai"), QStringLiteral("OpenAI"), QStringLiteral("https://api.openai.com/v1"), QStringLiteral("gpt-4o-mini")},
        {QStringLiteral("openrouter"), QStringLiteral("OpenRouter"), QStringLiteral("https://openrouter.ai/api/v1"), QStringLiteral("anthropic/claude-sonnet-4")},
        {QStringLiteral("ollama"), QStringLiteral("Ollama (local)"), QStringLiteral("http://127.0.0.1:11434/v1"), QStringLiteral("qwen2.5-coder:7b")},
        {QStringLiteral("lmstudio"), QStringLiteral("LM Studio"), QStringLiteral("http://127.0.0.1:1234/v1"), QStringLiteral("local-model")},
        {QStringLiteral("custom"), QStringLiteral("Custom"), QString(), QString()},
    };
    preset_ = new QComboBox(page);
    QString matchedPreset = QStringLiteral("custom");
    for (const Preset &preset : presets) {
      preset_->addItem(preset.label, preset.id);
      if (!preset.url.isEmpty() && draft_.baseUrl.startsWith(preset.url)) matchedPreset = preset.id;
    }
    preset_->setCurrentIndex(preset_->findData(matchedPreset));
    styleField(preset_);
    formLayout->addRow(fieldLabel(QStringLiteral("Preset")), preset_);
    const QVector<Preset> presetsCopy = presets; // MSVC: no simple capture of statics
    connect(preset_, &QComboBox::currentIndexChanged, this, [this, presetsCopy](int index) {
      const Preset &preset = presetsCopy[index];
      if (preset.id == QStringLiteral("custom")) return;
      if (baseUrl_ && !baseUrlTouched_) baseUrl_->setText(preset.url);
      if (model_ && !modelTouched_) model_->setText(preset.model);
    });

    baseUrl_ = new QLineEdit(draft_.baseUrl, page);
    baseUrl_->setPlaceholderText(QStringLiteral("https://chat.lazyconverter.space/v1"));
    baseUrl_->setFont(codeFont(12));
    styleField(baseUrl_);
    baseUrl_->setFont(codeFont(12));
    connect(baseUrl_, &QLineEdit::textChanged, this, [this](const QString &) { baseUrlTouched_ = true; });
    formLayout->addRow(fieldLabel(QStringLiteral("Base URL")), baseUrl_);
    formLayout->addRow(QString(), hint(QStringLiteral("Include the API version path, but not /chat/completions.")));

    model_ = new QLineEdit(draft_.model, page);
    model_->setPlaceholderText(QStringLiteral("gpt-4o-mini"));
    model_->setFont(codeFont(12));
    styleField(model_);
    model_->setFont(codeFont(12));
    connect(model_, &QLineEdit::textChanged, this, [this](const QString &) { modelTouched_ = true; });

    apiKeyEdit_ = new QLineEdit(page);
    apiKeyEdit_->setEchoMode(QLineEdit::Password);
    apiKeyEdit_->setFont(codeFont(12));
    apiKeyEdit_->setPlaceholderText(
        apiKey_.isEmpty() ? QStringLiteral("sk-…") : QStringLiteral("•••••••••••• (stored)"));
    styleField(apiKeyEdit_);
    apiKeyEdit_->setFont(codeFont(12));
    connect(apiKeyEdit_, &QLineEdit::textChanged, this, [this](const QString &) {
      keyTouched_ = true;
      keyCleared_ = false;
      updateKeyState();
    });

    formLayout->addRow(twoFieldRow(QStringLiteral("Model"), model_, QStringLiteral("API key"),
                                   keyFieldRow(apiKeyEdit_)));

    // Key state line + remove-stored-key action.
    auto *keyRow = new QWidget(page);
    auto *keyRowLayout = new QHBoxLayout(keyRow);
    keyRowLayout->setContentsMargins(0, 0, 0, 0);
    keyRowLayout->setSpacing(10);
    keyStateLabel_ = new QLabel(keyRow);
    keyStateLabel_->setFont(uiFont(10));
    QPalette keyStatePalette;
    keyStatePalette.setColor(QPalette::WindowText, theme().textTertiary);
    keyStateLabel_->setPalette(keyStatePalette);
    keyRowLayout->addWidget(keyStateLabel_, 1);
    clearKeyButton_ = new QPushButton(QStringLiteral("Remove stored key"), keyRow);
    clearKeyButton_->setFlat(true);
    clearKeyButton_->setCursor(Qt::PointingHandCursor);
    clearKeyButton_->setFont(uiFont(11));
    QPalette clearPalette = clearKeyButton_->palette();
    clearPalette.setColor(QPalette::ButtonText, theme().danger);
    clearKeyButton_->setPalette(clearPalette);
    connect(clearKeyButton_, &QPushButton::clicked, this, [this] {
      keyCleared_ = true;
      keyTouched_ = false;
      apiKeyEdit_->clear();
      updateKeyState();
    });
    keyRowLayout->addWidget(clearKeyButton_);
    formLayout->addRow(keyRow);

    // (Website sign-in lives in the Account section; hosted models are
    // coming soon, so no token management is shown here.)

    // Test connection.
    auto *actionsRow = new QWidget(page);
    auto *actionsLayout = new QHBoxLayout(actionsRow);
    actionsLayout->setContentsMargins(0, 4, 0, 0);
    actionsLayout->setSpacing(10);
    testButton_ = new QPushButton(page);
    testButton_->setCursor(Qt::PointingHandCursor);
    testButton_->setIcon(QIcon(iconPixmap(QStringLiteral("plug"), 13, theme().textSecondary,
                                          devicePixelRatioF())));
    testButton_->setText(QStringLiteral("Test connection"));
    testButton_->setFont(uiFont(12));
    connect(testButton_, &QPushButton::clicked, this, [this] {
      testButton_->setEnabled(false);
      testNoteLabel_->setText(QStringLiteral("Testing…"));
      const QString key = apiKeyEdit_->text().trimmed().isEmpty() ? apiKey_ : apiKeyEdit_->text().trimmed();
      emit testConnectionRequested(baseUrl_->text().trimmed(), key);
    });
    actionsLayout->addWidget(testButton_);
    testNoteLabel_ = hint(QStringLiteral("Checks the endpoint before saving."));
    actionsLayout->addWidget(testNoteLabel_);
    actionsLayout->addStretch(1);
    formLayout->addRow(actionsRow);

    testResultLabel_ = new QLabel(page);
    testResultLabel_->setWordWrap(true);
    testResultLabel_->setFont(uiFont(11));
    testResultLabel_->setAutoFillBackground(true);
    testResultLabel_->hide();
    formLayout->addRow(testResultLabel_);

    chipsHost_ = new QWidget(page);
    auto *chipsOuter = new QVBoxLayout(chipsHost_);
    chipsOuter->setContentsMargins(0, 10, 0, 0);
    chipsOuter->setSpacing(7);
    auto *eyebrow = new QLabel(QStringLiteral("AVAILABLE AT ENDPOINT"), chipsHost_);
    eyebrow->setFont(uiFont(10, QFont::DemiBold));
    QPalette eyebrowPalette;
    eyebrowPalette.setColor(QPalette::WindowText, theme().textTertiary);
    eyebrow->setPalette(eyebrowPalette);
    chipsOuter->addWidget(eyebrow);
    auto *chipsFlowHost = new QWidget(chipsHost_);
    chipsLayout_ = new QHBoxLayout(chipsFlowHost);
    chipsLayout_->setContentsMargins(0, 0, 0, 0);
    chipsLayout_->setSpacing(5);
    chipsLayout_->addStretch(1);
    chipsOuter->addWidget(chipsFlowHost);
    chipsHost_->hide();
    formLayout->addRow(chipsHost_);

    layout->addWidget(card);
  }

  // Agent engine card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("Agent engine"),
                                      QStringLiteral("Choose the agent loop that runs your tasks.")));
    activeEngine_ = draft_.agentEngine;
    auto *engineGrid = new QWidget(page);
    auto *engineLayout = new QGridLayout(engineGrid);
    engineLayout->setContentsMargins(0, 0, 0, 0);
    engineLayout->setHorizontalSpacing(8);
    engineLayout->setVerticalSpacing(8);
    struct EngineCard { QString id; QString icon; QString title; QString desc; };
    const QVector<EngineCard> engineCards{
        {QStringLiteral("langchain"), QStringLiteral("code"), QStringLiteral("LazyHarness"),
         QStringLiteral("LazyHarness agent runtime with tools, memory, and multi-provider support")},
        {QStringLiteral("claude"), QStringLiteral("claude"), QStringLiteral("Claude Agent"),
         QStringLiteral("Claude Agent SDK with subagents and sandboxing")},
        {QStringLiteral("opencode"), QStringLiteral("opencode"), QStringLiteral("OpenCode"),
         QStringLiteral("Drive the installed OpenCode CLI as the agent engine")},
        {QStringLiteral("antigravity"), QStringLiteral("antigravity"), QStringLiteral("Antigravity"),
         QStringLiteral("Drive the installed Antigravity CLI (agy) as the agent engine")},
        {QStringLiteral("cli"), QStringLiteral("terminal"), QStringLiteral("External CLI"),
         QStringLiteral("Run a custom agent command template in the project")},
    };
    auto cardButtons = std::make_shared<QHash<QString, EngineCardButton *>>();
    for (int i = 0; i < engineCards.size(); ++i) {
      const EngineCard &cardEntry = engineCards[i];
      auto *button = new EngineCardButton(cardEntry.icon, cardEntry.title, cardEntry.desc, engineGrid);
      button->cardActive = activeEngine_ == cardEntry.id;
      cardButtons->insert(cardEntry.id, button);
      engineLayout->addWidget(button, i / 2, i % 2);
      connect(button, &QAbstractButton::clicked, this, [this, cardEntry, cardButtons] {
        activeEngine_ = cardEntry.id;
        for (auto it = cardButtons->constBegin(); it != cardButtons->constEnd(); ++it) {
          it.value()->cardActive = it.key() == cardEntry.id;
          it.value()->update();
        }
        if (extrasHost_) extrasHost_->setVisible(cardEntry.id != QStringLiteral("local"));
        updateDirtyState();
      });
    }
    cardLayout->addWidget(engineGrid);

    extrasHost_ = new QWidget(page);
    auto *extrasLayout = new QVBoxLayout(extrasHost_);
    extrasLayout->setContentsMargins(0, 6, 0, 0);
    extrasLayout->setSpacing(10);
    QFormLayout *extrasForm = form(extrasLayout);

    opencodeModel_ = new QLineEdit(draft_.opencodeModel, page);
    opencodeModel_->setPlaceholderText(QStringLiteral("opencode/big-pickle"));
    opencodeModel_->setFont(codeFont(12));
    styleField(opencodeModel_);
    opencodeModel_->setFont(codeFont(12));
    extrasForm->addRow(fieldLabel(QStringLiteral("OpenCode model")), opencodeModel_);
    extrasForm->addRow(QString(), hint(QStringLiteral("Any model id printed by opencode models.")));

    opencodeKeyEdit_ = new QLineEdit(page);
    opencodeKeyEdit_->setEchoMode(QLineEdit::Password);
    opencodeKeyEdit_->setFont(codeFont(12));
    opencodeKeyEdit_->setPlaceholderText(draft_.opencodeApiKey.isEmpty()
                                            ? QStringLiteral("opencode.ai/console key")
                                            : QStringLiteral("•••••••••••• (stored)"));
    styleField(opencodeKeyEdit_);
    opencodeKeyEdit_->setFont(codeFont(12));
    extrasForm->addRow(fieldLabel(QStringLiteral("OpenCode API key")), keyFieldRow(opencodeKeyEdit_));
    extrasForm->addRow(QString(), hint(QStringLiteral(
        "With a key, OpenCode runs hosted by LazyCode (ACP) so its tools, permissions and goals "
        "come from this app. Without one, the installed CLI runs its own loop and its free usage.")));

    antigravityModel_ = new QLineEdit(draft_.antigravityModel, page);
    antigravityModel_->setPlaceholderText(QStringLiteral("gemini-4-hydrogen-high"));
    antigravityModel_->setFont(codeFont(12));
    styleField(antigravityModel_);
    antigravityModel_->setFont(codeFont(12));
    extrasForm->addRow(fieldLabel(QStringLiteral("Antigravity model")), antigravityModel_);
    extrasForm->addRow(QString(), hint(QStringLiteral("Any model id printed by agy models.")));

    claudeKeyEdit_ = new QLineEdit(page);
    claudeKeyEdit_->setEchoMode(QLineEdit::Password);
    claudeKeyEdit_->setFont(codeFont(12));
    claudeKeyEdit_->setPlaceholderText(draft_.claudeApiKey.isEmpty()
                                        ? QStringLiteral("sk-ant-…")
                                        : QStringLiteral("•••••••••••• (stored)"));
    styleField(claudeKeyEdit_);
    claudeKeyEdit_->setFont(codeFont(12));
    claudeModel_ = new QLineEdit(draft_.claudeModel, page);
    claudeModel_->setPlaceholderText(QStringLiteral("claude-sonnet-4-5"));
    claudeModel_->setFont(codeFont(12));
    styleField(claudeModel_);
    claudeModel_->setFont(codeFont(12));
    extrasForm->addRow(twoFieldRow(QStringLiteral("Anthropic API key"), keyFieldRow(claudeKeyEdit_),
                                   QStringLiteral("Claude model"), claudeModel_));

    claudePath_ = new QLineEdit(draft_.claudePath, page);
    claudePath_->setPlaceholderText(QStringLiteral("~/.local/bin/claude"));
    styleField(claudePath_);
    extrasForm->addRow(fieldLabel(QStringLiteral("Claude CLI path")), claudePath_);
    opencodePath_ = new QLineEdit(draft_.opencodePath, page);
    opencodePath_->setPlaceholderText(QStringLiteral("~/.opencode/bin/opencode"));
    styleField(opencodePath_);
    extrasForm->addRow(fieldLabel(QStringLiteral("OpenCode CLI path")), opencodePath_);
    antigravityPath_ = new QLineEdit(draft_.antigravityPath, page);
    antigravityPath_->setPlaceholderText(QStringLiteral("~/.gemini/bin/agy"));
    styleField(antigravityPath_);
    extrasForm->addRow(fieldLabel(QStringLiteral("Antigravity CLI path")), antigravityPath_);

    langchainProvider_ = new QComboBox(page);
    langchainProvider_->addItems({QStringLiteral("openai-compatible"), QStringLiteral("openai"),
                                  QStringLiteral("anthropic"), QStringLiteral("google")});
    int providerIdx = langchainProvider_->findText(draft_.langchainProvider);
    if (providerIdx >= 0) langchainProvider_->setCurrentIndex(providerIdx);
    styleField(langchainProvider_);
    extrasForm->addRow(fieldLabel(QStringLiteral("LazyHarness Provider")), langchainProvider_);

    langchainModel_ = new QLineEdit(draft_.langchainModel, page);
    langchainModel_->setPlaceholderText(QStringLiteral("gpt-4o-mini"));
    langchainModel_->setFont(codeFont(12));
    styleField(langchainModel_);
    langchainModel_->setFont(codeFont(12));
    extrasForm->addRow(fieldLabel(QStringLiteral("LazyHarness Model")), langchainModel_);

    langchainMaxTokens_ = new QSpinBox(page);
    langchainMaxTokens_->setRange(128, 128000);
    langchainMaxTokens_->setSingleStep(1024);
    langchainMaxTokens_->setValue(draft_.langchainMaxTokens);
    styleField(langchainMaxTokens_);
    extrasForm->addRow(fieldLabel(QStringLiteral("LazyHarness Max Tokens")), langchainMaxTokens_);

    langchainTemperature_ = new QDoubleSpinBox(page);
    langchainTemperature_->setRange(0.0, 2.0);
    langchainTemperature_->setSingleStep(0.1);
    langchainTemperature_->setDecimals(1);
    langchainTemperature_->setValue(draft_.langchainTemperature);
    styleField(langchainTemperature_);
    extrasForm->addRow(fieldLabel(QStringLiteral("LazyHarness Temperature")), langchainTemperature_);

    langchainBaseUrl_ = new QLineEdit(draft_.langchainBaseUrl, page);
    langchainBaseUrl_->setPlaceholderText(QStringLiteral("https://api.openai.com/v1"));
    langchainBaseUrl_->setFont(codeFont(12));
    styleField(langchainBaseUrl_);
    langchainBaseUrl_->setFont(codeFont(12));
    extrasForm->addRow(fieldLabel(QStringLiteral("LazyHarness Base URL (optional)")), langchainBaseUrl_);

    langchainKeyEdit_ = new QLineEdit(page);
    langchainKeyEdit_->setEchoMode(QLineEdit::Password);
    langchainKeyEdit_->setFont(codeFont(12));
    langchainKeyEdit_->setPlaceholderText(draft_.langchainApiKey.isEmpty()
                                        ? QStringLiteral("API key for provider")
                                        : QStringLiteral("•••••••••••• (stored)"));
    styleField(langchainKeyEdit_);
    langchainKeyEdit_->setFont(codeFont(12));
    extrasForm->addRow(fieldLabel(QStringLiteral("LazyHarness API key")), keyFieldRow(langchainKeyEdit_));

    cliCommand_ = new QLineEdit(draft_.cliEngineCommand, page);
    cliCommand_->setPlaceholderText(QStringLiteral("opencode run {prompt}"));
    styleField(cliCommand_);
    extrasForm->addRow(fieldLabel(QStringLiteral("Custom CLI command")), cliCommand_);
    extrasForm->addRow(hint(QStringLiteral(
        "Used by the External CLI engine. Placeholders: {prompt}, {workspace}, {model}; the prompt "
        "is shell-quoted. The command runs in the project directory and its output streams into "
        "the task. Leave a path empty to find the engine on PATH (or with CLAUDE_CODE_PATH, "
        "OPENCODE_BIN, AGY_BIN).")));

    acpHost_ = new SwitchButton(page);
    acpHost_->initChecked(draft_.acpHost);
    extrasLayout->addWidget(switchRow(
        QStringLiteral("Host CLI engines (ACP)"),
        QStringLiteral("Run agy, and opencode once it has a key above, as ACP agents so file, terminal "
                       "and permission actions go through this app."), acpHost_, page));
    sandbox_ = new SwitchButton(page);
    sandbox_->initChecked(draft_.sandbox);
    extrasLayout->addWidget(switchRow(
        QStringLiteral("Sandbox commands"),
        QStringLiteral("Use the SDK sandbox for shell commands when the platform supports it."),
        sandbox_, page));
    subagents_ = new SwitchButton(page);
    subagents_->initChecked(draft_.subagents);
    extrasLayout->addWidget(switchRow(
        QStringLiteral("Subagents"),
        QStringLiteral("Let the agent delegate exploration and review to specialized subagents."),
        subagents_, page));
    swarmEnabled_ = new SwitchButton(page);
    swarmEnabled_->initChecked(draft_.swarmEnabled);
    extrasLayout->addWidget(switchRow(
        QStringLiteral("Agent swarm"),
        QStringLiteral("Let the agent fan independent subtasks out to several role-based workers in "
                       "parallel. Each worker has its own context and budget; off by default."),
        swarmEnabled_, page));
    extrasHost_->setVisible(activeEngine_ != QStringLiteral("local"));
    cardLayout->addWidget(extrasHost_);

    layout->addWidget(card);
  }

  // Generation card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("Generation"),
                                      QStringLiteral("Controls for every request.")));
    QFormLayout *generation = form(cardLayout);

    temperature_ = new QSlider(Qt::Horizontal, page);
    temperature_->setRange(0, 20);
    temperature_->setSingleStep(1);
    temperature_->setValue(int(std::round(draft_.temperature * 10)));
    auto *temperatureHost = new QWidget(page);
    auto *temperatureLayout = new QHBoxLayout(temperatureHost);
    temperatureLayout->setContentsMargins(0, 0, 0, 0);
    temperatureLayout->setSpacing(8);
    auto *temperatureValue = new QLabel(QString::number(draft_.temperature, 'f', 1), temperatureHost);
    temperatureValue->setFont(uiFont(11));
    QPalette temperaturePalette;
    temperaturePalette.setColor(QPalette::WindowText, theme().textSecondary);
    temperatureValue->setPalette(temperaturePalette);
    temperatureLayout->addWidget(temperature_, 1);
    temperatureLayout->addWidget(temperatureValue);
    connect(temperature_, &QSlider::valueChanged, temperatureValue, [temperatureValue](int value) {
      temperatureValue->setText(QString::number(value / 10.0, 'f', 1));
    });
    maxTokens_ = new QSpinBox(page);
    maxTokens_->setRange(128, 128000);
    maxTokens_->setSingleStep(128);
    maxTokens_->setValue(draft_.maxTokens);
    styleField(maxTokens_);
    generation->addRow(twoFieldRow(QStringLiteral("Temperature"), temperatureHost,
                                   QStringLiteral("Max output tokens"), maxTokens_));

    maxToolRounds_ = new QSpinBox(page);
    maxToolRounds_->setRange(1, 5000);
    maxToolRounds_->setValue(draft_.maxToolRounds);
    styleField(maxToolRounds_);
    maxGoalRounds_ = new QSpinBox(page);
    maxGoalRounds_->setRange(1, 50);
    maxGoalRounds_->setValue(draft_.maxGoalRounds);
    styleField(maxGoalRounds_);
    generation->addRow(twoFieldRow(QStringLiteral("Max tool rounds"), maxToolRounds_,
                                   QStringLiteral("Max goal rounds"), maxGoalRounds_));
    generation->addRow(twoFieldRow(
        QStringLiteral("Safety cap on tool calls inside one turn."), new QWidget(page),
        QStringLiteral("Automatic continuation rounds for a goal."), new QWidget(page)));
    subagentDepth_ = new QSpinBox(page);
    subagentDepth_->setRange(0, 5);
    subagentDepth_->setValue(draft_.subagentDepth);
    styleField(subagentDepth_);
    goalBlockedAfter_ = new QSpinBox(page);
    goalBlockedAfter_->setRange(1, 50);
    goalBlockedAfter_->setValue(draft_.goalBlockedAfterRounds);
    styleField(goalBlockedAfter_);
    generation->addRow(twoFieldRow(QStringLiteral("Subagent depth"), subagentDepth_,
                                   QStringLiteral("Goal blocked after rounds"), goalBlockedAfter_));
    generation->addRow(twoFieldRow(
        QStringLiteral("Max delegation depth (0 = subagents cannot delegate further)."), new QWidget(page),
        QStringLiteral("Rounds a blocker must persist before 'blocked' is accepted."), new QWidget(page)));
    subagentMaxLive_ = new QSpinBox(page);
    subagentMaxLive_->setRange(1, 64);
    subagentMaxLive_->setValue(draft_.maxLiveSubagents);
    styleField(subagentMaxLive_);
    subagentMaxTurns_ = new QSpinBox(page);
    subagentMaxTurns_->setRange(1, 500);
    subagentMaxTurns_->setValue(draft_.subagentMaxTurns);
    styleField(subagentMaxTurns_);
    generation->addRow(twoFieldRow(QStringLiteral("Max concurrent children"), subagentMaxLive_,
                                   QStringLiteral("Child turn limit"), subagentMaxTurns_));
    generation->addRow(twoFieldRow(
        QStringLiteral("Live Agent-tool children per task tree."), new QWidget(page),
        QStringLiteral("Default tool-round cap per child when a definition sets none."), new QWidget(page)));
    swarmConcurrent_ = new QSpinBox(page);
    swarmConcurrent_->setRange(1, 16);
    swarmConcurrent_->setValue(draft_.swarmMaxConcurrent);
    styleField(swarmConcurrent_);
    swarmDepth_ = new QSpinBox(page);
    swarmDepth_->setRange(0, 3);
    swarmDepth_->setValue(draft_.swarmMaxDepth);
    styleField(swarmDepth_);
    generation->addRow(twoFieldRow(QStringLiteral("Swarm concurrent"), swarmConcurrent_,
                                   QStringLiteral("Swarm depth"), swarmDepth_));
    generation->addRow(twoFieldRow(
        QStringLiteral("Workers running at once (hard cap 16)."), new QWidget(page),
        QStringLiteral("Delegation depth (1 = workers cannot spawn)."), new QWidget(page)));
    swarmBudget_ = new QSpinBox(page);
    swarmBudget_->setRange(1000, 100000000);
    swarmBudget_->setSingleStep(10000);
    swarmBudget_->setValue(draft_.swarmTokenBudget);
    styleField(swarmBudget_);
    swarmTimeout_ = new QSpinBox(page);
    swarmTimeout_->setRange(1, 86400);
    swarmTimeout_->setValue(draft_.swarmWorkerTimeoutSec);
    styleField(swarmTimeout_);
    generation->addRow(twoFieldRow(QStringLiteral("Swarm token budget"), swarmBudget_,
                                   QStringLiteral("Worker timeout (s)"), swarmTimeout_));
    generation->addRow(twoFieldRow(
        QStringLiteral("Input+output tokens per root task."), new QWidget(page),
        QStringLiteral("A worker past this is cancelled with a partial result."), new QWidget(page)));

    enableTools_ = new SwitchButton(page);
    enableTools_->initChecked(draft_.enableTools);
    generation->addRow(switchRow(
        QStringLiteral("Agent tools"),
        QStringLiteral("Let the model list, read, search, edit and run commands in this project."),
        enableTools_, page));

    systemPrompt_ = new QTextEdit(draft_.systemPrompt, page);
    systemPrompt_->setFixedHeight(90);
    systemPrompt_->setPlaceholderText(QStringLiteral("Project conventions, preferred libraries, response style…"));
    styleField(systemPrompt_);
    generation->addRow(fieldLabel(QStringLiteral("Custom instructions")), systemPrompt_);
    generation->addRow(QString(), hint(QStringLiteral("Appended to the built-in agent instructions.")));

    cardLayout->addStretch(1);
    layout->addWidget(card);
  }

  layout->addStretch(1);
  return page;
}

void SettingsDialog::updateKeyState()
{
  const bool hasStoredKey = !apiKey_.isEmpty();
  if (!keyStateLabel_) return;
  if (keyCleared_) {
    keyStateLabel_->setText(QStringLiteral("The stored key will be removed when you save."));
  } else if (keyTouched_ && apiKeyEdit_ && !apiKeyEdit_->text().trimmed().isEmpty()) {
    keyStateLabel_->setText(hasStoredKey ? QStringLiteral("A new key will replace the stored key.")
                                          : QStringLiteral("A key will be stored when you save."));
  } else if (hasStoredKey) {
    keyStateLabel_->setText(SecretStore::vaultUnlocked(paths::secretsFile())
                                ? QStringLiteral("A key is stored in the encrypted app keychain.")
                                : QStringLiteral("A key is stored in plain text (no app keychain yet)."));
  } else {
    keyStateLabel_->setText(QStringLiteral("No API key stored yet."));
  }
  if (clearKeyButton_) clearKeyButton_->setVisible(hasStoredKey);
}

void SettingsDialog::setTestResult(bool ok, const QStringList &models, const QString &message)
{
  if (testButton_) testButton_->setEnabled(true);
  if (testNoteLabel_) testNoteLabel_->setText(QStringLiteral("Checks the endpoint before saving."));
  if (testResultLabel_) {
    testResultLabel_->setText(message);
    QPalette palette = testResultLabel_->palette();
    palette.setColor(QPalette::WindowText, ok ? theme().success : theme().danger);
    palette.setColor(QPalette::Window, ok ? theme().successSoft : theme().dangerSoft);
    palette.setColor(QPalette::Base, ok ? theme().successSoft : theme().dangerSoft);
    testResultLabel_->setPalette(palette);
    testResultLabel_->setVisible(true);
  }
  if (chipsHost_ && chipsLayout_) {
    while (chipsLayout_->count() > 1) {
      QLayoutItem *item = chipsLayout_->takeAt(0);
      if (QWidget *widget = item->widget()) widget->deleteLater();
      delete item;
    }
    int added = 0;
    for (const QString &model : models) {
      if (added++ >= 24) break;
      auto *chip = new ChipButton(model, chipsHost_);
      connect(chip, &QAbstractButton::clicked, this, [this, model] {
        model_->setText(model);
        modelTouched_ = true;
      });
      chipsLayout_->insertWidget(chipsLayout_->count() - 1, chip);
    }
    chipsHost_->setVisible(!models.isEmpty());
  }
}

QWidget *SettingsDialog::buildPermissionsPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);

  // Permission mode card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(
        QStringLiteral("Permission mode"),
        QStringLiteral("The default access level for new tasks. These gates are enforced in the "
                       "main process, not only in the UI.")));

    const PermissionPreset initial =
        presetForAccess(draft_.permissionRead, draft_.permissionWrite, draft_.permissionCommands);
    for (PermissionPreset preset : selectablePresets()) {
      auto *presetCard = new PermissionPresetCard(preset, card);
      presetCard->setObjectName(QStringLiteral("permissionPreset_") + presetId(preset));
      presetCard->setAccessibleName(presetLabel(preset));
      presetCard->setAccessibleDescription(presetDescription(preset));
      presetCard->setToolTip(presetDescription(preset));
      presetCard->setChecked(preset == initial);
      connect(presetCard, &QAbstractButton::clicked, this, [this, preset] {
        const PermissionPreset now = presetForAccess(
            permissionRead_ && permissionRead_->isChecked(),
            permissionWrite_ && permissionWrite_->isChecked(),
            permissionCommands_ && permissionCommands_->isChecked());
        if (preset == now) {
          syncPermissionPreset();
          return;
        }
        if (presetNeedsConfirmation(preset)) {
          pendingPermissionPreset_ = preset;
          if (permissionRiskAck_) permissionRiskAck_->setChecked(false);
          if (permissionRiskEnable_) permissionRiskEnable_->setEnabled(false);
          if (permissionRiskCard_) permissionRiskCard_->show();
          syncPermissionPreset();
          return;
        }
        applyPermissionPreset(preset);
      });
      permissionPresetCards_.append(presetCard);
      cardLayout->addWidget(presetCard);
    }

    permissionPresetSummary_ = new QLabel(card);
    permissionPresetSummary_->setFont(uiFont(10));
    permissionPresetSummary_->setWordWrap(true);
    {
      QPalette palette = permissionPresetSummary_->palette();
      palette.setColor(QPalette::WindowText, theme().textTertiary);
      permissionPresetSummary_->setPalette(palette);
    }
    cardLayout->addWidget(permissionPresetSummary_);

    // Risk acknowledgement (DSH RiskConfirmation): Full access is never applied
    // silently - it waits for the checkbox and the explicit enable action.
    permissionRiskCard_ = new QWidget(card);
    permissionRiskCard_->setObjectName(QStringLiteral("permissionRiskCard"));
    permissionRiskCard_->setAutoFillBackground(true);
    {
      QPalette palette = permissionRiskCard_->palette();
      palette.setColor(QPalette::Window, theme().dangerSoft);
      palette.setColor(QPalette::Base, theme().dangerSoft);
      permissionRiskCard_->setPalette(palette);
    }
    auto *riskLayout = new QVBoxLayout(permissionRiskCard_);
    riskLayout->setContentsMargins(14, 12, 14, 12);
    riskLayout->setSpacing(8);
    auto *riskTitle = new QLabel(QStringLiteral("Enable Full access?"), permissionRiskCard_);
    riskTitle->setFont(uiFont(12, QFont::DemiBold));
    {
      QPalette palette = riskTitle->palette();
      palette.setColor(QPalette::WindowText, theme().danger);
      riskTitle->setPalette(palette);
    }
    riskLayout->addWidget(riskTitle);
    auto *riskDesc = new QLabel(
        QStringLiteral("Full access reduces confirmation steps and lets the agent perform more "
                       "actions directly, including file changes and external commands. Only use "
                       "it when you trust the tasks ahead."),
        permissionRiskCard_);
    riskDesc->setFont(uiFont(11));
    riskDesc->setWordWrap(true);
    {
      QPalette palette = riskDesc->palette();
      palette.setColor(QPalette::WindowText, theme().textSecondary);
      riskDesc->setPalette(palette);
    }
    riskLayout->addWidget(riskDesc);
    permissionRiskAck_ =
        new QCheckBox(QStringLiteral("I understand the risks and want to continue"),
                      permissionRiskCard_);
    permissionRiskAck_->setObjectName(QStringLiteral("permissionRiskAck"));
    permissionRiskAck_->setFont(uiFont(11));
    riskLayout->addWidget(permissionRiskAck_);
    auto *riskButtons = new QHBoxLayout;
    riskButtons->addStretch(1);
    auto *riskCancel = new QPushButton(QStringLiteral("Cancel"), permissionRiskCard_);
    auto *riskEnable = new QPushButton(QStringLiteral("Enable Full access"), permissionRiskCard_);
    riskEnable->setObjectName(QStringLiteral("permissionRiskEnable"));
    permissionRiskEnable_ = riskEnable;
    riskEnable->setEnabled(false);
    connect(permissionRiskAck_, &QCheckBox::toggled, riskEnable, &QWidget::setEnabled);
    connect(riskCancel, &QPushButton::clicked, this, [this] {
      pendingPermissionPreset_ = PermissionPreset::Custom;
      if (permissionRiskAck_) permissionRiskAck_->setChecked(false);
      if (permissionRiskEnable_) permissionRiskEnable_->setEnabled(false);
      if (permissionRiskCard_) permissionRiskCard_->hide();
      syncPermissionPreset();
    });
    connect(riskEnable, &QPushButton::clicked, this, [this] {
      const PermissionPreset preset = pendingPermissionPreset_;
      pendingPermissionPreset_ = PermissionPreset::Custom;
      if (permissionRiskAck_) permissionRiskAck_->setChecked(false);
      if (permissionRiskCard_) permissionRiskCard_->hide();
      applyPermissionPreset(preset);
    });
    riskButtons->addWidget(riskCancel);
    riskButtons->addWidget(riskEnable);
    riskLayout->addLayout(riskButtons);
    permissionRiskCard_->hide();
    cardLayout->addWidget(permissionRiskCard_);

    layout->addWidget(card);
  }

  // Fine-grained access card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(
        QStringLiteral("Fine-grained access"),
        QStringLiteral("The individual tool gates behind the mode. Changing one selects Custom "
                       "when the combination no longer matches a preset.")));

    struct PermRow {
      QString key;
      QString icon;
      QString title;
      QString desc;
      bool value;
      SwitchButton **target;
    };
    const QVector<PermRow> rows{
        {QStringLiteral("read"), QStringLiteral("eye"), QStringLiteral("Read project files"),
         QStringLiteral("List, read and search files in the open project so the model can build context. Without this, LazyCode cannot inspect your code."),
         draft_.permissionRead, &permissionRead_},
        {QStringLiteral("write"), QStringLiteral("edit"), QStringLiteral("Edit project files"),
         QStringLiteral("Create and modify files. Every edit is shown as a diff and can be reverted from the task."),
         draft_.permissionWrite, &permissionWrite_},
        {QStringLiteral("commands"), QStringLiteral("terminal"), QStringLiteral("Run commands"),
         QStringLiteral("Execute shell commands inside the project, capped at 20 seconds per command. Review prompts before enabling this."),
         draft_.permissionCommands, &permissionCommands_},
    };
    for (const PermRow &row : rows) {
      auto *host = new QWidget(card);
      auto *hostLayout = new QHBoxLayout(host);
      hostLayout->setContentsMargins(0, 11, 0, 11);
      hostLayout->setSpacing(10);
      auto *chip = new ChipBox(theme().bgMuted, 7, host);
      chip->setFixedSize(27, 27);
      auto *chipLayout = new QHBoxLayout(chip);
      chipLayout->setContentsMargins(0, 0, 0, 0);
      auto *chipIcon = new QLabel(chip);
      chipIcon->setPixmap(iconPixmap(row.icon, 14, theme().textSecondary, devicePixelRatioF()));
      chipLayout->addWidget(chipIcon, 0, Qt::AlignCenter);
      hostLayout->addWidget(chip, 0, Qt::AlignTop);
      auto *copy = new QWidget(host);
      auto *copyLayout = new QVBoxLayout(copy);
      copyLayout->setContentsMargins(0, 0, 0, 0);
      copyLayout->setSpacing(2);
      auto *strong = new QLabel(row.title, copy);
      strong->setFont(uiFont(12, QFont::DemiBold));
      QPalette strongPalette;
      strongPalette.setColor(QPalette::WindowText, theme().textPrimary);
      strong->setPalette(strongPalette);
      auto *small = new QLabel(row.desc, copy);
      small->setFont(uiFont(10));
      small->setWordWrap(true);
      QPalette smallPalette;
      smallPalette.setColor(QPalette::WindowText, theme().textTertiary);
      small->setPalette(smallPalette);
      copyLayout->addWidget(strong);
      copyLayout->addWidget(small);
      hostLayout->addWidget(copy, 1);
      auto *toggle = new SwitchButton(host);
      toggle->initChecked(row.value);
      *row.target = toggle;
      // A manual gate change re-derives the preset (Custom when nothing matches)
      // and cancels any pending Full-access confirmation.
      connect(toggle, &QAbstractButton::toggled, this, [this](bool) {
        pendingPermissionPreset_ = PermissionPreset::Custom;
        if (permissionRiskCard_) permissionRiskCard_->hide();
        syncPermissionPreset();
      });
      hostLayout->addWidget(toggle, 0, Qt::AlignTop);
      cardLayout->addWidget(host);
    }

    layout->addWidget(card);
  }

  // Local-by-design notice card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    auto *notice = new ChipBox(theme().bgSubtle, 8, card);
    auto *noticeLayout = new QHBoxLayout(notice);
    noticeLayout->setContentsMargins(11, 10, 11, 10);
    noticeLayout->setSpacing(8);
    auto *noticeIcon = new QLabel(notice);
    noticeIcon->setPixmap(iconPixmap(QStringLiteral("shield"), 14, theme().primary, devicePixelRatioF()));
    noticeLayout->addWidget(noticeIcon, 0, Qt::AlignTop);
    auto *noticeText = new QLabel(
        QStringLiteral("<strong>Local by design.</strong> Files never leave this machine except as "
                       "context in requests to the endpoint you choose. The renderer has no direct "
                       "filesystem access."),
        notice);
    noticeText->setTextFormat(Qt::RichText);
    noticeText->setFont(uiFont(11));
    noticeText->setWordWrap(true);
    QPalette noticePalette;
    noticePalette.setColor(QPalette::WindowText, theme().textTertiary);
    noticeText->setPalette(noticePalette);
    noticeLayout->addWidget(noticeText, 1);
    cardLayout->addWidget(notice);

    layout->addWidget(card);
  }

  syncPermissionPreset();
  layout->addStretch(1);
  return page;
}

void SettingsDialog::applyPermissionPreset(PermissionPreset preset)
{
  if (preset == PermissionPreset::Custom) return;
  const PermissionAccess access = accessForPreset(preset);
  if (permissionRead_) permissionRead_->setChecked(access.read);
  if (permissionWrite_) permissionWrite_->setChecked(access.write);
  if (permissionCommands_) permissionCommands_->setChecked(access.commands);
  if (permissionRiskCard_) permissionRiskCard_->hide();
  syncPermissionPreset();
}

void SettingsDialog::syncPermissionPreset()
{
  if (!permissionRead_ || !permissionWrite_ || !permissionCommands_) return;
  const PermissionPreset preset =
      presetForAccess(permissionRead_->isChecked(), permissionWrite_->isChecked(),
                      permissionCommands_->isChecked());
  for (QAbstractButton *card : permissionPresetCards_) {
    auto *presetCard = static_cast<PermissionPresetCard *>(card);
    const bool checked = presetCard->preset() == preset;
    if (presetCard->isChecked() != checked) presetCard->setChecked(checked);
  }
  if (permissionPresetSummary_) {
    if (preset == PermissionPreset::Custom) {
      const int granted = int(permissionRead_->isChecked())
          + int(permissionWrite_->isChecked()) + int(permissionCommands_->isChecked());
      permissionPresetSummary_->setText(
          QStringLiteral("Custom mix · %1 of 3 gates granted.").arg(granted));
    } else {
      permissionPresetSummary_->setText(
          QStringLiteral("Current: %1. %2").arg(presetLabel(preset), presetDescription(preset)));
    }
  }
  if (permissionRiskCard_ && permissionRiskCard_->isVisible()
      && preset == pendingPermissionPreset_) {
    pendingPermissionPreset_ = PermissionPreset::Custom;
    permissionRiskCard_->hide();
  }
  updateDirtyState();
}

QWidget *SettingsDialog::buildSecretsPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);

  // settings.js Secrets tab: named rows with stored/unsaved tags + add form.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(
        QStringLiteral("Secrets & links"),
        QStringLiteral("Passwords, tokens and URLs the agent may need. Values are encrypted at rest "
                       "in the app keychain and injected as environment variables into agent "
                       "processes - never written into the conversation.")));

    secretsListHost_ = new QWidget(card);
    auto *listLayout = new QVBoxLayout(secretsListHost_);
    listLayout->setContentsMargins(0, 0, 0, 0);
    listLayout->setSpacing(6);
    listLayout->addStretch(1);
    cardLayout->addWidget(secretsListHost_);

    secretNameEdit_ = new QLineEdit(card);
    secretNameEdit_->setFont(codeFont(12));
    secretNameEdit_->setPlaceholderText(QStringLiteral("DEPLOY_URL"));
    styleField(secretNameEdit_);
    secretNameEdit_->setFont(codeFont(12));
    secretValueEdit_ = new QLineEdit(card);
    secretValueEdit_->setEchoMode(QLineEdit::Password);
    secretValueEdit_->setFont(codeFont(12));
    secretValueEdit_->setPlaceholderText(QStringLiteral("https://… or a password"));
    styleField(secretValueEdit_);
    secretValueEdit_->setFont(codeFont(12));

    auto *fieldsRow = new QWidget(card);
    auto *fieldsLayout = new QHBoxLayout(fieldsRow);
    fieldsLayout->setContentsMargins(0, 12, 0, 0);
    fieldsLayout->setSpacing(14);
    const auto fieldColumn = [fieldsRow](const QString &label, QWidget *widget) {
      auto *col = new QWidget(fieldsRow);
      auto *colLayout = new QVBoxLayout(col);
      colLayout->setContentsMargins(0, 0, 0, 0);
      colLayout->setSpacing(6);
      colLayout->addWidget(fieldLabel(label));
      colLayout->addWidget(widget);
      return col;
    };
    fieldsLayout->addWidget(fieldColumn(QStringLiteral("Name"), secretNameEdit_), 1);
    fieldsLayout->addWidget(fieldColumn(QStringLiteral("Value"), secretValueEdit_), 1);
    cardLayout->addWidget(fieldsRow);

    auto *actionsRow = new QWidget(card);
    auto *actionsLayout = new QHBoxLayout(actionsRow);
    actionsLayout->setContentsMargins(0, 4, 0, 0);
    actionsLayout->setSpacing(10);
    auto *addButton = new QPushButton(card);
    addButton->setCursor(Qt::PointingHandCursor);
    addButton->setIcon(QIcon(iconPixmap(QStringLiteral("plus"), 12, theme().textSecondary,
                                        devicePixelRatioF())));
    addButton->setText(QStringLiteral("Add secret"));
    addButton->setFont(uiFont(12));
    connect(addButton, &QPushButton::clicked, this, [this] {
      QString name = secretNameEdit_->text().trimmed().toUpper();
      for (QChar &ch : name) {
        if (!((ch >= QLatin1Char('A') && ch <= QLatin1Char('Z'))
              || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) || ch == QLatin1Char('_'))) {
          ch = QLatin1Char('_');
        }
      }
      const QString value = secretValueEdit_->text();
      static const QRegularExpression valid(QStringLiteral("^[A-Z][A-Z0-9_]{0,39}$"));
      if (!valid.match(name).hasMatch()) {
        emit toastRequested(QStringLiteral("Secret names start with a letter and use A-Z, 0-9 and _"), true);
        return;
      }
      if (value.isEmpty()) {
        emit toastRequested(QStringLiteral("Enter a value for the secret"), true);
        return;
      }
      secretDraft_.insert(name, value);
      secretRemoved_.remove(name);
      secretNameEdit_->clear();
      secretValueEdit_->clear();
      refreshSecretsRows();
    });
    actionsLayout->addWidget(addButton);
    actionsLayout->addWidget(hint(QStringLiteral("Reference one in a command as $NAME.")));
    actionsLayout->addStretch(1);
    vaultButton_ = new QPushButton(card);
    vaultButton_->setCursor(Qt::PointingHandCursor);
    vaultButton_->setFont(uiFont(12));
    vaultButton_->setToolTip(QStringLiteral("Encrypt all stored secrets with a master password"));
    connect(vaultButton_, &QPushButton::clicked, this, [this] {
      const QString file = paths::secretsFile();
      if (!SecretStore::vaultExists(file)) {
        if (SecretStore::createVaultWithPrompt(file))
          emit toastRequested(QStringLiteral("App keychain created — secrets are now encrypted at rest"),
                              false);
      } else if (!SecretStore::vaultUnlocked(file)) {
        (void)SecretStore::load(file); // prompts to unlock via the registered callback
      } else {
        SecretStore::lockVault(file);
        emit toastRequested(QStringLiteral("App keychain locked"), false);
      }
      refreshSecretsRows();
    });
    actionsLayout->addWidget(vaultButton_);
    changePasswordButton_ = new QPushButton(QStringLiteral("Change master password"), card);
    changePasswordButton_->setCursor(Qt::PointingHandCursor);
    changePasswordButton_->setFont(uiFont(12));
    changePasswordButton_->setFlat(true);
    connect(changePasswordButton_, &QPushButton::clicked, this, [this] {
      bool ok = false;
      const QString nw = QInputDialog::getText(this, QStringLiteral("Change master password"),
                                               QStringLiteral("New master password:"),
                                               QLineEdit::Password, QString(), &ok);
      if (!ok)
        return;
      if (nw.size() < 8) {
        emit toastRequested(QStringLiteral("Password must be at least 8 characters."), true);
        return;
      }
      bool ok2 = false;
      const QString confirm = QInputDialog::getText(this, QStringLiteral("Change master password"),
                                                    QStringLiteral("Confirm new master password:"),
                                                    QLineEdit::Password, QString(), &ok2);
      if (!ok2 || confirm != nw) {
        emit toastRequested(QStringLiteral("Passwords do not match."), true);
        return;
      }
      if (SecretStore::changeVaultPassword(paths::secretsFile(), nw))
        emit toastRequested(QStringLiteral("Master password changed"), false);
      else
        emit toastRequested(QStringLiteral("Could not change the master password."), true);
    });
    actionsLayout->addWidget(changePasswordButton_);
    forgetPasswordButton_ = new QPushButton(QStringLiteral("Forgot master password?"), card);
    forgetPasswordButton_->setCursor(Qt::PointingHandCursor);
    forgetPasswordButton_->setFont(uiFont(12));
    forgetPasswordButton_->setFlat(true);
    connect(forgetPasswordButton_, &QPushButton::clicked, this, [this] {
      const QString file = paths::secretsFile();
      if (!SecretStore::vaultExists(file))
        return;
      if (!SecretStore::vaultHasWebsiteTokenReset(file)) {
        emit toastRequested(
            QStringLiteral("No website sign-in token is linked to this keychain, so it cannot be "
                           "reset that way. Unlock with your current master password and sign in "
                           "(Account tab) first — token reset will then be available here."),
            true);
        return;
      }
      QStringList tokenValues;
      if (!promptGlassFields(
              this, QStringLiteral("Reset master password"),
              QStringLiteral("Forgot your master password? Paste your LazyCode login token to "
                             "prove it's your account. Your stored secrets stay encrypted and "
                             "untouched — you'll set a new password next."),
              {QStringLiteral("Paste your LazyCode login token")},
              QStringLiteral("Verify token"), &tokenValues))
        return;
      const QString token = tokenValues.value(0).trimmed();
      QString email;
      qint64 expiresAtSec = 0;
      if (!decodeWebsiteTokenClaims(token, &email, &expiresAtSec)
          || expiresAtSec <= QDateTime::currentSecsSinceEpoch()) {
        emit toastRequested(
            QStringLiteral("That token is invalid or expired. Sign in again to get a fresh one."),
            true);
        return;
      }
      if (!email.isEmpty() && !draft_.profileEmail.trimmed().isEmpty()
          && email.compare(draft_.profileEmail.trimmed(), Qt::CaseInsensitive) != 0) {
        emit toastRequested(QStringLiteral("That token belongs to a different account."), true);
        return;
      }
      QStringList passwordValues;
      if (!promptGlassFields(
              this, QStringLiteral("Set a new master password"),
              QStringLiteral("Token verified. Choose a new master password — your stored "
                             "secrets are kept exactly as they are."),
              {QStringLiteral("New master password"), QStringLiteral("Confirm new master password")},
              QStringLiteral("Set new password"), &passwordValues))
        return;
      if (passwordValues.value(0).size() < 8) {
        emit toastRequested(QStringLiteral("Password must be at least 8 characters."), true);
        return;
      }
      if (passwordValues.value(0) != passwordValues.value(1)) {
        emit toastRequested(QStringLiteral("Passwords do not match."), true);
        return;
      }
      if (SecretStore::resetVaultPasswordWithWebsiteToken(file, token, passwordValues.value(0)))
        emit toastRequested(QStringLiteral("Master password reset — keychain unlocked"), false);
      else
        emit toastRequested(QStringLiteral("That token does not match this keychain."), true);
      refreshSecretsRows();
    });
    actionsLayout->addWidget(forgetPasswordButton_);
    cardLayout->addWidget(actionsRow);

    auto *notice = new QWidget(card);
    auto *noticeLayout = new QHBoxLayout(notice);
    noticeLayout->setContentsMargins(11, 10, 11, 10);
    noticeLayout->setSpacing(8);
    auto *noticeIcon = new QLabel(notice);
    noticeIcon->setPixmap(iconPixmap(QStringLiteral("alert"), 14, theme().primary, devicePixelRatioF()));
    noticeLayout->addWidget(noticeIcon, 0, Qt::AlignTop);
    secretsNotice_ = new QLabel(
        QStringLiteral("No app keychain yet — secrets are stored as individual owner-only files."),
        notice);
    secretsNotice_->setFont(uiFont(11));
    secretsNotice_->setWordWrap(true);
    QPalette noticePalette;
    noticePalette.setColor(QPalette::WindowText, theme().textTertiary);
    secretsNotice_->setPalette(noticePalette);
    noticeLayout->addWidget(secretsNotice_, 1);
    cardLayout->addWidget(notice);

    layout->addWidget(card);
  }

  refreshSecretsRows();
  layout->addStretch(1);
  return page;
}

void SettingsDialog::refreshSecretsRows()
{
  if (!secretsListHost_) return;
  auto *layout = qobject_cast<QVBoxLayout *>(secretsListHost_->layout());
  if (!layout) return;
  while (layout->count() > 1) {
    QLayoutItem *item = layout->takeAt(0);
    if (QWidget *widget = item->widget()) widget->deleteLater();
    delete item;
  }

  QStringList names = draft_.namedSecrets.keys();
  for (const QString &name : secretDraft_.keys()) {
    if (!names.contains(name)) names.append(name);
  }
  names.sort();
  bool any = false;
  for (const QString &name : names) {
    if (secretRemoved_.contains(name)) continue;
    any = true;
    auto *row = new SecretRowBox(secretsListHost_);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(10, 7, 10, 7);
    rowLayout->setSpacing(10);
    auto *nameLabel = new QLabel(name, row);
    nameLabel->setFont(codeFont(11.5));
    nameLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    QPalette namePalette;
    namePalette.setColor(QPalette::WindowText, theme().textPrimary);
    nameLabel->setPalette(namePalette);
    rowLayout->addWidget(nameLabel, 1);
    const bool unsaved = secretDraft_.contains(name);
    auto *tag = new ChipBox(theme().dark ? theme().fillSecondary : theme().bgMuted, 8, row);
    auto *tagLayout = new QHBoxLayout(tag);
    tagLayout->setContentsMargins(6, 2, 6, 2);
    auto *tagLabel = new QLabel(unsaved ? QStringLiteral("UNSAVED") : QStringLiteral("STORED"), tag);
    {
      QFont tagFont = uiFont(10, QFont::DemiBold);
      tagFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.36);
      tagLabel->setFont(tagFont);
    }
    QPalette tagPalette;
    tagPalette.setColor(QPalette::WindowText, theme().textTertiary);
    tagLabel->setPalette(tagPalette);
    tagLayout->addWidget(tagLabel);
    rowLayout->addWidget(tag);
    auto *masked = new QLabel(QStringLiteral("••••••••"), row);
    {
      QFont maskedFont = codeFont(10);
      maskedFont.setLetterSpacing(QFont::AbsoluteSpacing, 2.0);
      masked->setFont(maskedFont);
    }
    QPalette maskedPalette;
    maskedPalette.setColor(QPalette::WindowText, theme().textMuted);
    masked->setPalette(maskedPalette);
    rowLayout->addWidget(masked);
    auto *remove = new QPushButton(QStringLiteral("Remove"), row);
    remove->setFlat(true);
    remove->setCursor(Qt::PointingHandCursor);
    remove->setFont(uiFont(11));
    QPalette removePalette = remove->palette();
    removePalette.setColor(QPalette::ButtonText, theme().danger);
    remove->setPalette(removePalette);
    connect(remove, &QPushButton::clicked, this, [this, name] {
      secretDraft_.remove(name);
      secretRemoved_.insert(name);
      refreshSecretsRows();
    });
    rowLayout->addWidget(remove);
    layout->insertWidget(layout->count() - 1, row);
  }
  if (!any) {
    layout->insertWidget(layout->count() - 1,
                         hint(QStringLiteral("No secrets stored yet.")));
  }

  const QString file = paths::secretsFile();
  if (secretsNotice_) {
    if (SecretStore::vaultExists(file)) {
      QString text = SecretStore::vaultUnlocked(file)
          ? QStringLiteral("Secrets are encrypted at rest in the app keychain vault.")
          : QStringLiteral("The app keychain is locked — unlock it to use stored secrets.");
      const qint64 rememberExpiry = SecretStore::rememberedUnlockExpiryMs(file);
      if (rememberExpiry > 0)
        text += QStringLiteral(" Unlocked until %1 — you'll be asked again after that "
                               "(14-day remember).")
                    .arg(QDateTime::fromMSecsSinceEpoch(rememberExpiry)
                             .toString(QStringLiteral("d MMM yyyy")));
      secretsNotice_->setText(text);
    } else {
      secretsNotice_->setText(QStringLiteral(
          "No app keychain yet — secrets are stored as individual owner-only files. "
          "Create a keychain to encrypt them with a master password."));
    }
  }
  if (vaultButton_) {
    vaultButton_->setText(!SecretStore::vaultExists(file)
                              ? QStringLiteral("Create app keychain")
                              : (SecretStore::vaultUnlocked(file)
                                     ? QStringLiteral("Lock keychain")
                                     : QStringLiteral("Unlock keychain")));
  }
  if (changePasswordButton_)
    changePasswordButton_->setVisible(SecretStore::vaultUnlocked(file));
  if (forgetPasswordButton_)
    forgetPasswordButton_->setVisible(SecretStore::vaultExists(file));
  updateDirtyState();
}

QWidget *SettingsDialog::buildMcpPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);

  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(caption(QStringLiteral("MCP servers")));
    cardLayout->addWidget(hint(QStringLiteral(
        "JSON object of servers: {\"name\": {\"command\": \"npx\", \"args\": [...], \"env\": {...}}}. "
        "Restart the app after changing them.")));
    mcp_ = new QTextEdit(card);
    mcp_->setFont(codeFont(11));
    mcp_->setFixedHeight(180);
    styleField(mcp_);
    mcp_->setPlainText(QString::fromUtf8(QJsonDocument(draft_.mcpServers).toJson(QJsonDocument::Indented)));
    cardLayout->addWidget(mcp_);
    auto *mcpError = new QLabel(card);
    mcpError->setWordWrap(true);
    mcpError->setFont(uiFont(10));
    QPalette errorPalette = mcpError->palette();
    errorPalette.setColor(QPalette::WindowText, theme().danger);
    mcpError->setPalette(errorPalette);
    mcpError->setVisible(false);
    cardLayout->addWidget(mcpError);
    connect(mcp_, &QTextEdit::textChanged, mcpError, [this, mcpError] {
      QJsonParseError parseError;
      const QJsonDocument doc = QJsonDocument::fromJson(mcp_->toPlainText().toUtf8(), &parseError);
      if (parseError.error != QJsonParseError::NoError) {
        mcpError->setText(QStringLiteral("Invalid JSON (offset %1): %2 — changes will not be saved until fixed.")
                              .arg(parseError.offset)
                              .arg(parseError.errorString()));
        mcpError->setVisible(true);
      } else if (!doc.isObject()) {
        mcpError->setText(QStringLiteral("Expected a top-level JSON object — changes will not be saved until fixed."));
        mcpError->setVisible(true);
      } else {
        mcpError->setVisible(false);
      }
    });
    layout->addWidget(card);
  }

  layout->addStretch(1);
  return page;
}

QWidget *SettingsDialog::buildAgentsPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);

  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("Agents"),
                                      QStringLiteral("Swarm roles and delegation workers.")));
    auto *description = new QLabel(
        QStringLiteral("Roles are markdown files with frontmatter (name, description, tools, model, "
                       "max_turns, max_tokens, can_write, can_spawn). Project roles override user "
                       "roles, which override the built-ins. Changes apply to the next spawned worker."),
        card);
    description->setWordWrap(true);
    description->setFont(uiFont(11));
    QPalette descriptionPalette = description->palette();
    descriptionPalette.setColor(QPalette::WindowText, theme().textTertiary);
    description->setPalette(descriptionPalette);
    cardLayout->addWidget(description);

    auto *host = new QWidget(card);
    auto *hostLayout = new QHBoxLayout(host);
    hostLayout->setContentsMargins(0, 6, 0, 0);
    hostLayout->setSpacing(10);
    rolesList_ = new QListWidget(host);
    rolesList_->setFixedWidth(220);
    rolesList_->setMinimumHeight(300);
    rolesList_->setFont(uiFont(11));
    roleEditor_ = new QPlainTextEdit(host);
    roleEditor_->setFont(codeFont(12));
    roleEditor_->setPlaceholderText(QStringLiteral("Select a role to edit its markdown."));
    roleEditor_->setMinimumHeight(300);
    hostLayout->addWidget(rolesList_, 0);
    hostLayout->addWidget(roleEditor_, 1);
    cardLayout->addWidget(host, 1);

    rolePathLabel_ = new QLabel(card);
    rolePathLabel_->setFont(uiFont(10));
    rolePathLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QPalette pathPalette = rolePathLabel_->palette();
    pathPalette.setColor(QPalette::WindowText, theme().textMuted);
    rolePathLabel_->setPalette(pathPalette);
    cardLayout->addWidget(rolePathLabel_);

    auto *buttons = new QWidget(card);
    auto *buttonLayout = new QHBoxLayout(buttons);
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->setSpacing(6);
    auto *newRole = new QPushButton(QStringLiteral("New role"), buttons);
    auto *openFolder = new QPushButton(QStringLiteral("Open folder"), buttons);
    roleSave_ = new QPushButton(QStringLiteral("Save role"), buttons);
    roleDelete_ = new QPushButton(QStringLiteral("Delete role"), buttons);
    buttonLayout->addWidget(newRole);
    buttonLayout->addWidget(openFolder);
    buttonLayout->addStretch(1);
    buttonLayout->addWidget(roleDelete_);
    buttonLayout->addWidget(roleSave_);
    cardLayout->addWidget(buttons);

    connect(rolesList_, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem *current, QListWidgetItem *) {
              currentRolePath_ = current ? current->data(Qt::UserRole).toString() : QString();
              const QString builtin = current ? current->data(Qt::UserRole + 1).toString() : QString();
              const bool hasRole = !currentRolePath_.isEmpty();
              roleSave_->setEnabled(hasRole);
              roleDelete_->setEnabled(hasRole);
              roleEditor_->setReadOnly(!hasRole);
              if (!hasRole) {
                roleEditor_->setPlainText(builtin);
                rolePathLabel_->setText(builtin.isEmpty()
                    ? QStringLiteral("No role files yet.")
                    : QStringLiteral("Built-in definition (read-only). Create a project role with the same name to override it."));
                return;
              }
              QFile file(currentRolePath_);
              if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                roleEditor_->setPlainText(QString::fromUtf8(file.readAll()));
              }
              rolePathLabel_->setText(currentRolePath_);
            });
    connect(roleSave_, &QPushButton::clicked, this, [this] {
      if (currentRolePath_.isEmpty()) return;
      QSaveFile file(currentRolePath_);
      if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        emit toastRequested(QStringLiteral("Could not write the role file"), true);
        return;
      }
      file.write(roleEditor_->toPlainText().toUtf8());
      if (!file.commit()) {
        emit toastRequested(QStringLiteral("Could not save the role file"), true);
        return;
      }
      emit rolesChanged();
      emit toastRequested(QStringLiteral("Role saved"), false);
    });
    connect(roleDelete_, &QPushButton::clicked, this, [this] {
      if (currentRolePath_.isEmpty()) return;
      if (QMessageBox::question(this, QStringLiteral("Delete role"),
                                QStringLiteral("Delete %1?").arg(QFileInfo(currentRolePath_).fileName()))
          != QMessageBox::Yes) {
        return;
      }
      QFile::remove(currentRolePath_);
      currentRolePath_.clear();
      emit rolesChanged();
      refreshRoles();
    });
    connect(newRole, &QPushButton::clicked, this, [this] {
      bool accepted = false;
      const QString name = QInputDialog::getText(this, QStringLiteral("New role"),
                                                 QStringLiteral("Role name (letters, digits, - or _)"),
                                                 QLineEdit::Normal, QString(), &accepted)
                               .trimmed();
      if (!accepted || name.isEmpty()) return;
      static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_-]+$"));
      if (!valid.match(name).hasMatch()) {
        emit toastRequested(QStringLiteral("Invalid role name"), true);
        return;
      }
      const QString directory = workspaceRoot_.isEmpty()
          ? QDir(paths::userDataDir()).filePath(QStringLiteral("agents"))
          : QDir(workspaceRoot_).filePath(QStringLiteral(".lazycoder/agents"));
      QDir().mkpath(directory);
      const QString path = QDir(directory).filePath(name + QStringLiteral(".md"));
      if (QFileInfo::exists(path)) {
        emit toastRequested(QStringLiteral("That role file already exists"), true);
        return;
      }
      QFile file(path);
      if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        emit toastRequested(QStringLiteral("Could not create the role file"), true);
        return;
      }
      file.write(QStringLiteral(
                     "---\nname: %1\ndescription: %1 worker\ntools: [list_files, read_file, "
                     "search_files, glob_files]\nmodel:\nmax_turns: 15\nmax_tokens: 60000\n"
                     "can_write: false\ncan_spawn: false\n---\n"
                     "You are a %1 specialist. Complete the delegated task and return a compact "
                     "result with file paths as evidence.\n")
                     .arg(name)
                     .toUtf8());
      file.close();
      emit rolesChanged();
      refreshRoles();
      for (int row = 0; row < rolesList_->count(); ++row) {
        if (rolesList_->item(row)->data(Qt::UserRole).toString() == path) {
          rolesList_->setCurrentRow(row);
          break;
        }
      }
    });
    connect(openFolder, &QPushButton::clicked, this, [this] {
      const QString directory = workspaceRoot_.isEmpty()
          ? QDir(paths::userDataDir()).filePath(QStringLiteral("agents"))
          : QDir(workspaceRoot_).filePath(QStringLiteral(".lazycoder/agents"));
      QDir().mkpath(directory);
      QDesktopServices::openUrl(QUrl::fromLocalFile(directory));
    });

    refreshRoles();
    layout->addWidget(card);
  }

  layout->addStretch(1);
  return page;
}

void SettingsDialog::refreshRoles()
{
  if (!rolesList_) return;
  const QString previous = currentRolePath_;
  QSignalBlocker blocker(rolesList_);
  rolesList_->clear();
  QSet<QString> seen;
  QSet<QString> fileNames;
  const auto addDirectory = [this, &seen, &fileNames](const QString &directory, const QString &scope) {
    const QFileInfoList files =
        QDir(directory).entryInfoList({QStringLiteral("*.md")}, QDir::Files, QDir::Name);
    for (const QFileInfo &info : files) {
      const QString path = info.absoluteFilePath();
      if (seen.contains(path)) continue;
      seen.insert(path);
      fileNames.insert(info.completeBaseName());
      auto *item = new QListWidgetItem(
          QStringLiteral("%1  ·  %2").arg(info.completeBaseName(), scope), rolesList_);
      item->setData(Qt::UserRole, path);
      item->setToolTip(path);
    }
  };
  if (!workspaceRoot_.isEmpty()) {
    addDirectory(QDir(workspaceRoot_).filePath(QStringLiteral(".lazycoder/agents")),
                 QStringLiteral("project"));
    addDirectory(QDir(workspaceRoot_).filePath(QStringLiteral(".harness/agents")),
                 QStringLiteral("project"));
  }
  addDirectory(QDir(paths::userDataDir()).filePath(QStringLiteral("agents")), QStringLiteral("user"));
  addDirectory(QDir::homePath() + QStringLiteral("/.lazycoder/agents"), QStringLiteral("user"));
  addDirectory(QDir::homePath() + QStringLiteral("/.harness/agents"), QStringLiteral("user"));
  // Built-ins not overridden by a file are listed read-only.
  const RoleRegistry builtins;
  for (const AgentRole &role : builtins.roles()) {
    if (fileNames.contains(role.name)) continue;
    auto *item = new QListWidgetItem(
        QStringLiteral("%1  ·  built-in").arg(role.name), rolesList_);
    item->setData(Qt::UserRole, QString());
    const QString markdown = QStringLiteral("---\nname: %1\ndescription: %2\ntools: [%3]\n"
                                            "model: %4\nmax_turns: %5\ncan_write: %6\n"
                                            "can_spawn: %7\n---\n%8\n")
        .arg(role.name, role.description, role.allowedTools.join(QStringLiteral(", ")),
             role.model.isEmpty() ? QStringLiteral("inherit") : role.model)
        .arg(role.maxTurns > 0 ? role.maxTurns : 30)
        .arg(role.canWrite ? QStringLiteral("true") : QStringLiteral("false"),
             role.canSpawn ? QStringLiteral("true") : QStringLiteral("false"), role.systemPrompt);
    item->setData(Qt::UserRole + 1, markdown);
    item->setToolTip(role.description);
  }

  int selectRow = -1;
  if (!previous.isEmpty()) {
    for (int row = 0; row < rolesList_->count(); ++row) {
      if (rolesList_->item(row)->data(Qt::UserRole).toString() == previous) {
        selectRow = row;
        break;
      }
    }
  }
  if (selectRow < 0 && rolesList_->count() > 0) selectRow = 0;
  if (selectRow >= 0) {
    rolesList_->setCurrentRow(selectRow);
    // setCurrentRow was inside the signal blocker: load the editor explicitly.
    currentRolePath_ = rolesList_->item(selectRow)->data(Qt::UserRole).toString();
    QFile file(currentRolePath_);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
      roleEditor_->setReadOnly(false);
      roleEditor_->setPlainText(QString::fromUtf8(file.readAll()));
    }
    rolePathLabel_->setText(currentRolePath_);
  }
  if (roleSave_) roleSave_->setEnabled(selectRow >= 0);
  if (roleDelete_) roleDelete_->setEnabled(selectRow >= 0);
  if (selectRow < 0 && roleEditor_) {
    roleEditor_->clear();
    rolePathLabel_->setText(QStringLiteral("No role files yet."));
  }
}

QWidget *SettingsDialog::buildAccountPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);

  // Account card: identity + sign in/out.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("Account"),
                                      QStringLiteral("Your LazyCode account and hosted usage.")));

    // Identity (from the website/Google sign-in; read-only here).
    auto *hero = new QWidget(card);
    auto *heroLayout = new QHBoxLayout(hero);
    heroLayout->setContentsMargins(0, 0, 0, 0);
    heroLayout->setSpacing(12);
    const QString displayName = draft_.signedIn
        ? (draft_.profileName.isEmpty() ? QStringLiteral("Signed in") : draft_.profileName)
        : QStringLiteral("Not signed in");
    accountAvatar_ = new Avatar(draft_.profileName.isEmpty() ? QStringLiteral("?")
                                                            : draft_.profileName.left(1),
                                44, hero);
    heroLayout->addWidget(accountAvatar_, 0, Qt::AlignTop);
    auto *heroCopy = new QWidget(hero);
    auto *heroCopyLayout = new QVBoxLayout(heroCopy);
    heroCopyLayout->setContentsMargins(0, 0, 0, 0);
    heroCopyLayout->setSpacing(2);
    accountNameLabel_ = new QLabel(displayName, heroCopy);
    accountNameLabel_->setFont(uiFont(14, QFont::DemiBold));
    {
      QPalette palette = accountNameLabel_->palette();
      palette.setColor(QPalette::WindowText, theme().textPrimary);
      accountNameLabel_->setPalette(palette);
    }
    accountEmailLabel_ = new QLabel(draft_.signedIn
                                        ? (draft_.profileEmail.isEmpty()
                                               ? QStringLiteral("lazycoder account")
                                               : draft_.profileEmail)
                                        : QStringLiteral("Sign in on the website to use hosted "
                                                         "LazyCode models."),
                                  heroCopy);
    accountEmailLabel_->setFont(uiFont(11));
    accountEmailLabel_->setWordWrap(true);
    {
      QPalette palette = accountEmailLabel_->palette();
      palette.setColor(QPalette::WindowText, theme().textMuted);
      accountEmailLabel_->setPalette(palette);
    }
    heroCopyLayout->addWidget(accountNameLabel_);
    heroCopyLayout->addWidget(accountEmailLabel_);
    heroLayout->addWidget(heroCopy, 1);
    cardLayout->addWidget(hero);

    accountAuthButton_ = new QPushButton(
        draft_.signedIn ? QStringLiteral("Sign out") : QStringLiteral("Sign in with website…"), card);
    accountAuthButton_->setFlat(true);
    accountAuthButton_->setCursor(Qt::PointingHandCursor);
    accountAuthButton_->setFont(uiFont(12));
    {
      QPalette palette = accountAuthButton_->palette();
      palette.setColor(QPalette::ButtonText, draft_.signedIn ? theme().danger : theme().textSecondary);
      accountAuthButton_->setPalette(palette);
    }
    connect(accountAuthButton_, &QPushButton::clicked, this, [this] {
      if (draft_.signedIn) {
        emit signOutRequested();
        return;
      }
      if (promptForWebsiteToken(this, draft_)) {
        accountNameLabel_->setText(draft_.profileName.isEmpty() ? QStringLiteral("Signed in")
                                                                : draft_.profileName);
        accountEmailLabel_->setText(draft_.profileEmail.isEmpty()
                                        ? QStringLiteral("lazycoder account")
                                        : draft_.profileEmail);
        if (accountAvatar_)
          accountAvatar_->setInitial(draft_.profileName.isEmpty() ? QStringLiteral("?")
                                                                  : draft_.profileName.left(1));
        accountAuthButton_->setText(QStringLiteral("Sign out"));
        QPalette palette = accountAuthButton_->palette();
        palette.setColor(QPalette::ButtonText, theme().danger);
        accountAuthButton_->setPalette(palette);
        // Reflect the new identity in the General profile labels too.
        if (profileName_)
          profileName_->setText(draft_.profileName.isEmpty() ? QStringLiteral("Signed in")
                                                             : draft_.profileName);
        if (profileEmail_)
          profileEmail_->setText(draft_.profileEmail.isEmpty() ? QStringLiteral("lazycoder account")
                                                              : draft_.profileEmail);
        emit toastRequested(QStringLiteral("Signed in"), false);
        updateDirtyState();
      }
    });
    cardLayout->addWidget(accountAuthButton_, 0, Qt::AlignLeft);

    layout->addWidget(card);
  }

  // Hosted usage card: placeholder until hosted LazyCode models launch.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("LazyCode usage"),
                                      QStringLiteral("Hosted model usage for this account.")));
    auto *usageCard = new QWidget(card);
    usageCard->setAutoFillBackground(true);
    {
      QPalette cardPalette = usageCard->palette();
      cardPalette.setColor(QPalette::Window, theme().bgSubtle);
      cardPalette.setColor(QPalette::Base, theme().bgSubtle);
      usageCard->setPalette(cardPalette);
    }
    auto *usageCardLayout = new QVBoxLayout(usageCard);
    usageCardLayout->setContentsMargins(12, 12, 12, 12);
    usageCardLayout->setSpacing(8);
    const auto usageRow = [&usageCardLayout, usageCard](const QString &label, const QString &value) {
      auto *row = new QWidget(usageCard);
      auto *rowLayout = new QHBoxLayout(row);
      rowLayout->setContentsMargins(0, 0, 0, 0);
      rowLayout->addWidget(fieldLabel(label));
      rowLayout->addStretch(1);
      auto *valueLabel = new QLabel(value, row);
      valueLabel->setFont(uiFont(12, QFont::DemiBold));
      QPalette palette = valueLabel->palette();
      palette.setColor(QPalette::WindowText, theme().textSecondary);
      valueLabel->setPalette(palette);
      rowLayout->addWidget(valueLabel);
      auto *chip = new QLabel(QStringLiteral("Coming soon"), row);
      chip->setFont(uiFont(10, QFont::DemiBold));
      QPalette chipPalette = chip->palette();
      chipPalette.setColor(QPalette::WindowText, theme().accent);
      chip->setPalette(chipPalette);
      rowLayout->addWidget(chip);
      usageCardLayout->addWidget(row);
    };
    usageRow(QStringLiteral("Tokens used"), QStringLiteral("—"));
    usageRow(QStringLiteral("Hosted models"), QStringLiteral("—"));
    auto *note = new QLabel(
        QStringLiteral("Hosted LazyCode models haven't launched yet, so there is no hosted "
                       "usage to show. Usage on your own endpoint is counted in the Usage "
                       "dashboard (account menu)."),
        usageCard);
    note->setFont(uiFont(11));
    note->setWordWrap(true);
    {
      QPalette palette = note->palette();
      palette.setColor(QPalette::WindowText, theme().textTertiary);
      note->setPalette(palette);
    }
    usageCardLayout->addWidget(note);
    cardLayout->addWidget(usageCard);

    layout->addWidget(card);
  }

  layout->addStretch(1);
  return page;
}

QWidget *SettingsDialog::buildAboutPage()
{
  QVBoxLayout *layout = nullptr;
  QWidget *page = pageShell(&layout);

  // settings.js About tab: hero, environment rows, external links, reset.

  // About card: hero.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    auto *hero = new QWidget(card);
    auto *heroLayout = new QHBoxLayout(hero);
    heroLayout->setContentsMargins(0, 0, 0, 0);
    heroLayout->setSpacing(14);
    auto *logo = new QLabel(hero);
    logo->setPixmap(appIcon().pixmap(40, 40));
    logo->setFixedSize(40, 40);
    heroLayout->addWidget(logo, 0, Qt::AlignTop);
    auto *heroCopy = new QWidget(hero);
    auto *heroCopyLayout = new QVBoxLayout(heroCopy);
    heroCopyLayout->setContentsMargins(0, 0, 0, 0);
    heroCopyLayout->setSpacing(2);
    auto *heroTitle = new QLabel(QStringLiteral("LazyCode"), heroCopy);
    heroTitle->setFont(uiFont(15, QFont::DemiBold));
    QPalette heroPalette;
    heroPalette.setColor(QPalette::WindowText, theme().textPrimary);
    heroTitle->setPalette(heroPalette);
    auto *version = new QLabel(QStringLiteral("Version %1").arg(QStringLiteral(LAZYCODER_VERSION)),
                               heroCopy);
    version->setFont(codeFont(10));
    QPalette versionPalette;
    versionPalette.setColor(QPalette::WindowText, theme().textTertiary);
    version->setPalette(versionPalette);
    auto *copy = new QLabel(
        QStringLiteral("A local-first agentic coding workspace for building with AI — tasks, "
                       "agents, terminals and Docker in one native desktop app."),
        heroCopy);
    copy->setFont(uiFont(11));
    copy->setWordWrap(true);
    QPalette copyPalette;
    copyPalette.setColor(QPalette::WindowText, theme().textSecondary);
    copy->setPalette(copyPalette);
    heroCopyLayout->addWidget(heroTitle);
    heroCopyLayout->addWidget(version);
    heroCopyLayout->addWidget(copy);
    heroLayout->addWidget(heroCopy, 1);
    cardLayout->addWidget(hero);
    layout->addWidget(card);
  }

  // Environment card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("Environment"), QString()));
    QFormLayout *environment = form(cardLayout);
    const auto envRow = [&environment, card](const QString &label, const QString &value, bool copyable) -> QWidget * {
      if (copyable) {
        auto *button = new QPushButton(value, card);
        button->setFlat(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setFont(codeFont(11.5));
        QPalette buttonPalette = button->palette();
        buttonPalette.setColor(QPalette::ButtonText, theme().textSecondary);
        button->setPalette(buttonPalette);
        environment->addRow(fieldLabel(label), button);
        return button;
      }
      auto *valueLabel = new QLabel(value, card);
      valueLabel->setFont(codeFont(11.5));
      valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
      QPalette palette;
      palette.setColor(QPalette::WindowText, theme().textPrimary);
      valueLabel->setPalette(palette);
      environment->addRow(fieldLabel(label), valueLabel);
      return static_cast<QWidget *>(valueLabel);
    };
    envRow(QStringLiteral("Version"), QStringLiteral(LAZYCODER_VERSION), false);
    envRow(QStringLiteral("Platform"),
           QSysInfo::prettyProductName() + QStringLiteral(" / ") + QSysInfo::currentCpuArchitecture(), false);
    if (QWidget *dataButton = envRow(QStringLiteral("Data"), paths::userDataDir(), true)) {
      auto *copyButton = qobject_cast<QPushButton *>(dataButton);
      if (copyButton) {
        connect(copyButton, &QPushButton::clicked, this, [this] {
          QApplication::clipboard()->setText(paths::userDataDir());
          emit toastRequested(QStringLiteral("Path copied"), false);
        });
      }
    }
    layout->addWidget(card);
  }

  // Links card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    auto *linksRow = new QWidget(card);
    auto *linksLayout = new QHBoxLayout(linksRow);
    linksLayout->setContentsMargins(0, 10, 0, 0);
    linksLayout->setSpacing(8);
    const auto linkButton = [linksRow, this](const QIcon &icon, const QString &label, const QString &url) {
      auto *button = new QPushButton(linksRow);
      button->setCursor(Qt::PointingHandCursor);
      button->setIcon(icon);
      button->setText(label);
      button->setFont(uiFont(12));
      connect(button, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
      return button;
    };
    const auto githubIcon = [this] {
      const int px = qMax(12, int(12 * devicePixelRatioF()));
      const QImage mark(QStringLiteral(":/resources/github.svg"));
      const QImage scaled = mark.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                                .convertToFormat(QImage::Format_ARGB32_Premultiplied);
      QImage tinted(scaled.size(), QImage::Format_ARGB32_Premultiplied);
      tinted.fill(theme().textSecondary);
      QPainter painter(&tinted);
      painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
      painter.drawImage(0, 0, scaled);
      painter.end();
      QPixmap pixmap = QPixmap::fromImage(tinted);
      pixmap.setDevicePixelRatio(devicePixelRatioF());
      return QIcon(pixmap);
    };
    linksLayout->addWidget(linkButton(
        QIcon(iconPixmap(QStringLiteral("globe"), 12, theme().textSecondary, devicePixelRatioF())),
        QStringLiteral("lazycode.lazyconverter.space"),
        QStringLiteral("https://lazycode.lazyconverter.space")));
    linksLayout->addWidget(linkButton(githubIcon(), QStringLiteral("github.com/SanjaiM89"),
                                      QStringLiteral("https://github.com/SanjaiM89")));
    linksLayout->addStretch(1);
    cardLayout->addWidget(linksRow);
    layout->addWidget(card);
  }

  // Legal card.
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(QStringLiteral("Legal"),
                                      QStringLiteral("Terms & Privacy — read them on our website.")));
    auto *legalRow = new QWidget(card);
    auto *legalLayout = new QHBoxLayout(legalRow);
    legalLayout->setContentsMargins(0, 0, 0, 0);
    legalLayout->setSpacing(8);
    const auto linkButton = [legalRow, this](const QIcon &icon, const QString &label, const QString &url) {
      auto *button = new QPushButton(legalRow);
      button->setCursor(Qt::PointingHandCursor);
      button->setIcon(icon);
      button->setText(label);
      button->setFont(uiFont(12));
      connect(button, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
      return button;
    };
    legalLayout->addWidget(linkButton(
        QIcon(iconPixmap(QStringLiteral("globe"), 12, theme().textSecondary, devicePixelRatioF())),
        QStringLiteral("Terms & Conditions"),
        QStringLiteral("https://lazycode.lazyconverter.space/terms")));
    legalLayout->addWidget(linkButton(
        QIcon(iconPixmap(QStringLiteral("shield"), 12, theme().textSecondary, devicePixelRatioF())),
        QStringLiteral("Privacy Policy"),
        QStringLiteral("https://lazycode.lazyconverter.space/privacy")));
    legalLayout->addStretch(1);
    cardLayout->addWidget(legalRow);
    layout->addWidget(card);
  }

  // Reset card (danger).
  {
    auto *card = sectionCard(page);
    auto *cardLayout = qobject_cast<QVBoxLayout *>(card->layout());
    cardLayout->addWidget(sectionHead(
        QStringLiteral("Reset"),
        QStringLiteral("Restore defaults, clear the stored key and mark onboarding incomplete.")));
    auto *resetButton = new QPushButton(QStringLiteral("Reset all settings"), card);
    resetButton->setCursor(Qt::PointingHandCursor);
    resetButton->setFont(uiFont(12));
    QPalette resetPalette = resetButton->palette();
    resetPalette.setColor(QPalette::ButtonText, theme().danger);
    resetButton->setPalette(resetPalette);
    connect(resetButton, &QPushButton::clicked, this, [this] {
      if (QMessageBox::question(this, QStringLiteral("Reset all settings?"),
                                QStringLiteral("Restore defaults, clear the stored key and mark "
                                               "onboarding incomplete.")) == QMessageBox::Yes) {
        emit resetRequested();
      }
    });
    cardLayout->addWidget(resetButton, 0, Qt::AlignLeft);
    layout->addWidget(card);
  }

  layout->addStretch(1);
  return page;
}

// ------------------------------------------------------------------- result
void SettingsDialog::applyTo(AppSettings *settings) const
{
  if (!settings) return;
  settings->signedIn = draft_.signedIn;
  if (themePicker_) settings->theme = themePicker_->current();
  else if (theme_) settings->theme = theme_->currentText();
  settings->profileName = draft_.profileName;
  settings->profileEmail = draft_.profileEmail;
  settings->profilePhotoUrl = draft_.profilePhotoUrl;
  if (density_) settings->uiDensity = density_->currentData().toString();
  if (language_) settings->language = language_->currentData().toString();
  if (fontSize_) settings->fontSize = fontSize_->value();
  if (uiScale_) settings->uiScale = uiScale_->currentData().toInt();
  if (animations_) settings->animations = animations_->isChecked();
  if (sendKey_) settings->sendKey = sendKey_->currentIndex() == 1 ? QStringLiteral("mod-enter")
                                                                  : QStringLiteral("enter");
  if (baseUrl_) settings->baseUrl = baseUrl_->text().trimmed();
  if (model_) settings->model = model_->text().trimmed();
  if (temperature_) settings->temperature = temperature_->value() / 10.0;
  if (maxTokens_) settings->maxTokens = maxTokens_->value();
  if (systemPrompt_) settings->systemPrompt = systemPrompt_->toPlainText();
  if (permissionRead_) settings->permissionRead = permissionRead_->isChecked();
  if (permissionWrite_) settings->permissionWrite = permissionWrite_->isChecked();
  if (permissionCommands_) settings->permissionCommands = permissionCommands_->isChecked();
  if (sandbox_) settings->sandbox = sandbox_->isChecked();
  if (subagentDepth_) settings->subagentDepth = subagentDepth_->value();
  if (subagentMaxLive_) settings->maxLiveSubagents = subagentMaxLive_->value();
  if (subagentMaxTurns_) settings->subagentMaxTurns = subagentMaxTurns_->value();
  if (swarmConcurrent_) settings->swarmMaxConcurrent = swarmConcurrent_->value();
  if (swarmDepth_) settings->swarmMaxDepth = swarmDepth_->value();
  if (swarmBudget_) settings->swarmTokenBudget = swarmBudget_->value();
  if (swarmTimeout_) settings->swarmWorkerTimeoutSec = swarmTimeout_->value();
  if (goalBlockedAfter_) settings->goalBlockedAfterRounds = goalBlockedAfter_->value();
  if (maxToolRounds_) settings->maxToolRounds = maxToolRounds_->value();
  if (maxGoalRounds_) settings->maxGoalRounds = maxGoalRounds_->value();
  if (notifications_) settings->notifications = notifications_->isChecked();
  if (sidebarWidth_) settings->sidebarWidth = sidebarWidth_->value();
  // updateUrl intentionally not editable in Settings (fixed endpoint);
  // any previously saved value is preserved untouched.
  if (!activeEngine_.isEmpty()) settings->agentEngine = activeEngine_;
  if (cliCommand_) settings->cliEngineCommand = cliCommand_->text().trimmed();
  if (claudeModel_) settings->claudeModel = claudeModel_->text().trimmed();
  if (opencodeModel_) settings->opencodeModel = opencodeModel_->text().trimmed();
  if (antigravityModel_) settings->antigravityModel = antigravityModel_->text().trimmed();
  if (claudePath_) settings->claudePath = claudePath_->text().trimmed();
  if (opencodePath_) settings->opencodePath = opencodePath_->text().trimmed();
  if (antigravityPath_) settings->antigravityPath = antigravityPath_->text().trimmed();
  if (langchainProvider_) settings->langchainProvider = langchainProvider_->currentText();
  if (langchainModel_) settings->langchainModel = langchainModel_->text().trimmed();
  if (langchainMaxTokens_) settings->langchainMaxTokens = langchainMaxTokens_->value();
  if (langchainTemperature_) settings->langchainTemperature = langchainTemperature_->value();
  if (langchainBaseUrl_) settings->langchainBaseUrl = langchainBaseUrl_->text().trimmed();
  {
    QJsonObject named = settings->namedSecrets;
    for (const QString &name : secretRemoved_) named.remove(name);
    for (auto it = secretDraft_.constBegin(); it != secretDraft_.constEnd(); ++it) {
      named.insert(it.key(), it.value());
    }
    settings->namedSecrets = named;
  }
  if (!claudeKeyEdit_ || !claudeKeyEdit_->text().trimmed().isEmpty()) {
    if (claudeKeyEdit_) settings->claudeApiKey = claudeKeyEdit_->text().trimmed();
  }
  if (opencodeKeyEdit_ && !opencodeKeyEdit_->text().trimmed().isEmpty()) {
    settings->opencodeApiKey = opencodeKeyEdit_->text().trimmed();
  }
  if (langchainKeyEdit_ && !langchainKeyEdit_->text().trimmed().isEmpty()) {
    settings->langchainApiKey = langchainKeyEdit_->text().trimmed();
  }
  if (acpHost_) settings->acpHost = acpHost_->isChecked();
  if (subagents_) settings->subagents = subagents_->isChecked();
  if (swarmEnabled_) settings->swarmEnabled = swarmEnabled_->isChecked();
  if (enableTools_) settings->enableTools = enableTools_->isChecked();
  if (model_) {
    QStringList recent{settings->model};
    for (const QString &name : draft_.recentModels) {
      if (!recent.contains(name)) recent.append(name);
    }
    while (recent.size() > 8) recent.removeLast();
    settings->recentModels = recent;
  }
  if (mcp_) {
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(mcp_->toPlainText().toUtf8(), &parseError);
    if (parseError.error == QJsonParseError::NoError && document.isObject()) {
      settings->mcpServers = document.object();
    } else {
      logWarn(QStringLiteral("settings: ignoring invalid MCP servers JSON: %1")
                  .arg(parseError.error != QJsonParseError::NoError
                           ? parseError.errorString()
                           : QStringLiteral("expected a top-level JSON object")));
    }
  }
}

QString SettingsDialog::apiKey() const
{
  // settings.js draftKey semantics: untouched keeps the stored key, typing
  // replaces it, and the remove action clears it.
  if (keyCleared_) return QString();
  if (keyTouched_ && apiKeyEdit_) return apiKeyEdit_->text().trimmed();
  return apiKey_;
}

void SettingsDialog::setTab(const QString &tab)
{
  static const QHash<QString, int> rows{
      {QStringLiteral("general"), 0},   {QStringLiteral("models"), 1},
      {QStringLiteral("permissions"), 2}, {QStringLiteral("secrets"), 3},
      {QStringLiteral("mcp"), 4},      {QStringLiteral("engines"), 1},
      {QStringLiteral("agents"), 5},   {QStringLiteral("account"), 6},
      {QStringLiteral("about"), 7}};
  if (nav_) {
    const int row = rows.value(tab, 0);
    nav_->setCurrentRow(row);
    if (stack_) stack_->setCurrentIndex(row);
    if (row == 3) refreshSecretsRows(); // Secrets page: refresh keychain state
    if (row == 5) refreshRoles();       // Agents page: pick up external edits
  }
}

} // namespace lazycoder

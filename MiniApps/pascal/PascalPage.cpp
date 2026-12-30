#include "PascalPage.h"
#include "PascalMapWidget.h"
#include "PascalPlanGenerator.h"
#include "PascalViewport.h"
#include "core/theme.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyle>
#include <QTabWidget>
#include <QResizeEvent>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtMath>
#include <functional>

namespace lazycoder::pascal {

namespace {

QString cssColor(const QColor& c)
{
    return QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
}

const Theme& studioTheme()
{
    return lazycoder::ThemeManager::instance().theme();
}

QColor studioAccent()
{
    const Theme& t = studioTheme();
    return t.violet.isValid() ? t.violet : t.primary;
}

QColor studioAccentFg()
{
    const Theme& t = studioTheme();
    return t.violetFg.isValid() ? t.violetFg : QColor(QStringLiteral("#1c1c1c"));
}

QIcon studioIcon(const QString& kind, const QColor& color, int size = 18)
{
    QPixmap pm(size * 2, size * 2);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color, 1.55, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    auto line = [&](double x1, double y1, double x2, double y2) { p.drawLine(QPointF(x1, y1), QPointF(x2, y2)); };
    auto rect = [&](double x, double y, double w, double h) { p.drawRoundedRect(QRectF(x, y, w, h), 1.6, 1.6); };
    if (kind == QStringLiteral("wall")) {
        rect(2.5, 4, 13, 10);
        line(2.5, 9, 15.5, 9);
        line(7, 4, 7, 9);
        line(11.5, 9, 11.5, 14);
    } else if (kind == QStringLiteral("room")) {
        rect(3, 3, 12, 12);
        line(3, 3, 8, 8);
        line(15, 15, 10.5, 10.5);
    } else if (kind == QStringLiteral("slab")) {
        QPolygonF poly;
        poly << QPointF(2.5, 12) << QPointF(6.5, 6) << QPointF(15.5, 6) << QPointF(11.5, 12);
        p.drawPolygon(poly);
        line(2.5, 12, 11.5, 12);
    } else if (kind == QStringLiteral("roof")) {
        p.drawPolyline(QPolygonF() << QPointF(2.5, 11) << QPointF(9, 4) << QPointF(15.5, 11));
        line(4.5, 11, 4.5, 14.5);
        line(13.5, 11, 13.5, 14.5);
        line(4.5, 14.5, 13.5, 14.5);
    } else if (kind == QStringLiteral("door")) {
        rect(4.5, 2.5, 9, 13);
        p.drawEllipse(QPointF(11.2, 9.3), 1.0, 1.0);
        line(2.5, 15.5, 15.5, 15.5);
    } else if (kind == QStringLiteral("window")) {
        rect(2.5, 3.5, 13, 11);
        line(9, 3.5, 9, 14.5);
        line(2.5, 9, 15.5, 9);
    } else if (kind == QStringLiteral("column")) {
        rect(6, 3, 6, 12);
        line(4, 3, 14, 3);
        line(4, 15, 14, 15);
    } else if (kind == QStringLiteral("stair")) {
        p.drawPolyline(QPolygonF() << QPointF(3, 15) << QPointF(3, 11.5) << QPointF(6.5, 11.5)
                                   << QPointF(6.5, 8.5) << QPointF(10, 8.5) << QPointF(10, 5.5)
                                   << QPointF(13.5, 5.5) << QPointF(13.5, 2.5));
    } else if (kind == QStringLiteral("furniture")) {
        rect(2.5, 6, 13, 7);
        rect(3.5, 3.5, 11, 3.5);
        line(2.5, 13, 2.5, 15.5);
        line(15.5, 13, 15.5, 15.5);
        line(7, 6, 7, 13);
        line(11, 6, 11, 13);
    } else if (kind == QStringLiteral("tree")) {
        p.drawPolyline(QPolygonF() << QPointF(9, 2.5) << QPointF(4.5, 9) << QPointF(7, 9)
                                   << QPointF(3, 14) << QPointF(15, 14) << QPointF(11, 9)
                                   << QPointF(13.5, 9) << QPointF(9, 2.5));
        line(9, 13, 9, 16);
    } else if (kind == QStringLiteral("fence")) {
        line(3, 4, 3, 15);
        line(9, 4, 9, 15);
        line(15, 4, 15, 15);
        line(2, 7, 16, 7);
        line(2, 11.5, 16, 11.5);
        p.drawPolyline(QPolygonF() << QPointF(3, 4) << QPointF(4.6, 5.6));
    } else if (kind == QStringLiteral("select")) {
        QPolygonF poly;
        poly << QPointF(4.5, 2.5) << QPointF(4.5, 14.5) << QPointF(7.6, 11.6)
             << QPointF(10.2, 16) << QPointF(12.2, 15) << QPointF(9.6, 10.8)
             << QPointF(13.8, 10.8);
        p.drawPolygon(poly);
    } else if (kind == QStringLiteral("delete")) {
        line(3.5, 5, 14.5, 5);
        line(6.5, 5, 7, 2.8);
        line(7, 2.8, 11, 2.8);
        line(11, 2.8, 11.5, 5);
        p.drawPolyline(QPolygonF() << QPointF(5, 5) << QPointF(5.8, 15.5) << QPointF(12.2, 15.5) << QPointF(13, 5));
        line(7.5, 7.5, 7.8, 13);
        line(10.5, 7.5, 10.2, 13);
    } else if (kind == QStringLiteral("measure")) {
        rect(2.5, 6, 13, 6);
        for (double x : {5.0, 7.5, 10.0, 12.5}) line(x, 6, x, x == 7.5 || x == 12.5 ? 9.5 : 8.2);
    } else if (kind == QStringLiteral("paint")) {
        p.drawEllipse(QPointF(9, 9), 6.2, 6.2);
        p.drawEllipse(QPointF(6.8, 6.8), 1.2, 1.2);
        p.drawEllipse(QPointF(11.4, 6.6), 1.2, 1.2);
        p.drawEllipse(QPointF(6.8, 11.2), 1.2, 1.2);
        p.drawEllipse(QPointF(10.6, 11.6), 1.8, 1.8);
    } else if (kind == QStringLiteral("orbit")) {
        p.drawArc(QRectF(3, 3, 12, 12), 35 * 16, 270 * 16);
        p.drawPolyline(QPolygonF() << QPointF(13.5, 2.8) << QPointF(15.2, 5.8) << QPointF(11.6, 6.4));
    } else if (kind == QStringLiteral("pan")) {
        line(9, 2.5, 9, 15.5);
        line(2.5, 9, 15.5, 9);
        p.drawPolyline(QPolygonF() << QPointF(6.8, 4.8) << QPointF(9, 2.5) << QPointF(11.2, 4.8));
        p.drawPolyline(QPolygonF() << QPointF(6.8, 13.2) << QPointF(9, 15.5) << QPointF(11.2, 13.2));
        p.drawPolyline(QPolygonF() << QPointF(4.8, 6.8) << QPointF(2.5, 9) << QPointF(4.8, 11.2));
        p.drawPolyline(QPolygonF() << QPointF(13.2, 6.8) << QPointF(15.5, 9) << QPointF(13.2, 11.2));
    } else if (kind == QStringLiteral("site")) {
        p.drawPolyline(QPolygonF() << QPointF(2.5, 14) << QPointF(6.5, 8) << QPointF(9.5, 12)
                                   << QPointF(12.5, 7) << QPointF(15.5, 14));
        p.drawEllipse(QPointF(13, 4.2), 1.8, 1.8);
    } else if (kind == QStringLiteral("layers")) {
        p.drawPolygon(QPolygonF() << QPointF(9, 2.8) << QPointF(15.5, 6.4) << QPointF(9, 10) << QPointF(2.5, 6.4));
        p.drawPolyline(QPolygonF() << QPointF(2.5, 9.8) << QPointF(9, 13.4) << QPointF(15.5, 9.8));
        p.drawPolyline(QPolygonF() << QPointF(2.5, 12.6) << QPointF(9, 16) << QPointF(15.5, 12.6));
    } else if (kind == QStringLiteral("sparkles")) {
        p.drawPolygon(QPolygonF() << QPointF(7, 2.5) << QPointF(8.2, 6) << QPointF(11.5, 7.2)
                                  << QPointF(8.2, 8.4) << QPointF(7, 12) << QPointF(5.8, 8.4)
                                  << QPointF(2.5, 7.2) << QPointF(5.8, 6));
        p.drawPolygon(QPolygonF() << QPointF(13.5, 10) << QPointF(14.2, 12) << QPointF(16, 12.8)
                                  << QPointF(14.2, 13.5) << QPointF(13.5, 15.5) << QPointF(12.8, 13.5)
                                  << QPointF(11, 12.8) << QPointF(12.8, 12));
    } else if (kind == QStringLiteral("grid")) {
        rect(2.5, 2.5, 13, 13);
        line(7, 2.5, 7, 15.5);
        line(11, 2.5, 11, 15.5);
        line(2.5, 7, 15.5, 7);
        line(2.5, 11, 15.5, 11);
    } else if (kind == QStringLiteral("save")) {
        p.drawPolyline(QPolygonF() << QPointF(3, 3) << QPointF(13.2, 3) << QPointF(15.5, 5.3)
                                   << QPointF(15.5, 15) << QPointF(2.5, 15) << QPointF(2.5, 3.5) << QPointF(3, 3));
        rect(5.5, 3, 6, 4.5);
        rect(5, 10, 8, 5);
    } else if (kind == QStringLiteral("open")) {
        p.drawPolyline(QPolygonF() << QPointF(2.5, 13.5) << QPointF(2.5, 4.5) << QPointF(7, 4.5)
                                   << QPointF(8.6, 6.3) << QPointF(14, 6.3) << QPointF(14, 8.5));
        p.drawPolyline(QPolygonF() << QPointF(2.5, 13.5) << QPointF(4.8, 8.5) << QPointF(16, 8.5) << QPointF(14, 13.5) << QPointF(2.5, 13.5));
    } else if (kind == QStringLiteral("export")) {
        line(9, 11.5, 9, 2.8);
        p.drawPolyline(QPolygonF() << QPointF(5.8, 5.8) << QPointF(9, 2.8) << QPointF(12.2, 5.8));
        p.drawPolyline(QPolygonF() << QPointF(3, 10) << QPointF(3, 15) << QPointF(15, 15) << QPointF(15, 10));
    } else if (kind == QStringLiteral("undo") || kind == QStringLiteral("redo")) {
        const bool redo = kind == QStringLiteral("redo");
        if (redo) {
            p.drawArc(QRectF(3.5, 5, 11, 9), -20 * 16, -220 * 16);
            p.drawPolyline(QPolygonF() << QPointF(11.5, 2.8) << QPointF(14.8, 5.4) << QPointF(11.2, 7.8));
        } else {
            p.drawArc(QRectF(3.5, 5, 11, 9), 200 * 16, 220 * 16);
            p.drawPolyline(QPolygonF() << QPointF(6.5, 2.8) << QPointF(3.2, 5.4) << QPointF(6.8, 7.8));
        }
    } else if (kind == QStringLiteral("plus")) {
        line(9, 3.5, 9, 14.5);
        line(3.5, 9, 14.5, 9);
    } else if (kind == QStringLiteral("search")) {
        p.drawEllipse(QPointF(7.8, 7.8), 4.8, 4.8);
        line(11.4, 11.4, 15.5, 15.5);
    } else if (kind == QStringLiteral("play")) {
        p.drawPolygon(QPolygonF() << QPointF(5, 3) << QPointF(14.5, 9) << QPointF(5, 15));
    } else if (kind == QStringLiteral("sun")) {
        p.drawEllipse(QPointF(9, 9), 3.2, 3.2);
        for (int i = 0; i < 8; ++i) {
            const double a = 2.0 * 3.14159265358979323846 * i / 8.0;
            line(9 + std::cos(a) * 5.3, 9 + std::sin(a) * 5.3, 9 + std::cos(a) * 7.2, 9 + std::sin(a) * 7.2);
        }
    } else if (kind == QStringLiteral("cube")) {
        p.drawPolygon(QPolygonF() << QPointF(9, 2.5) << QPointF(15.5, 6.2) << QPointF(15.5, 12)
                                  << QPointF(9, 15.8) << QPointF(2.5, 12) << QPointF(2.5, 6.2));
        line(9, 2.5, 9, 9.1);
        line(9, 9.1, 15.5, 6.2);
        line(9, 9.1, 2.5, 6.2);
        line(9, 9.1, 9, 15.8);
    } else if (kind == QStringLiteral("back")) {
        line(11, 3.5, 5.5, 9);
        line(5.5, 9, 11, 14.5);
        line(5.5, 9, 15.5, 9);
    } else if (kind == QStringLiteral("fit")) {
        p.drawPolyline(QPolygonF() << QPointF(2.8, 6.5) << QPointF(2.8, 2.8) << QPointF(6.5, 2.8));
        p.drawPolyline(QPolygonF() << QPointF(11.5, 2.8) << QPointF(15.2, 2.8) << QPointF(15.2, 6.5));
        p.drawPolyline(QPolygonF() << QPointF(15.2, 11.5) << QPointF(15.2, 15.2) << QPointF(11.5, 15.2));
        p.drawPolyline(QPolygonF() << QPointF(6.5, 15.2) << QPointF(2.8, 15.2) << QPointF(2.8, 11.5));
    } else if (kind == QStringLiteral("zoom-in") || kind == QStringLiteral("zoom-out")) {
        p.drawEllipse(QPointF(7.8, 7.8), 4.8, 4.8);
        line(11.4, 11.4, 15.5, 15.5);
        line(5.5, 7.8, 10.1, 7.8);
        if (kind == QStringLiteral("zoom-in")) line(7.8, 5.5, 7.8, 10.1);
    } else if (kind == QStringLiteral("reset")) {
        p.drawArc(QRectF(3, 3, 12, 12), 40 * 16, 290 * 16);
        p.drawPolyline(QPolygonF() << QPointF(14.2, 2.6) << QPointF(15.2, 6.2) << QPointF(11.6, 6.6));
    } else if (kind == QStringLiteral("template")) {
        rect(2.5, 2.5, 5.5, 5.5);
        rect(10, 2.5, 5.5, 5.5);
        rect(2.5, 10, 5.5, 5.5);
        rect(10, 10, 5.5, 5.5);
    } else if (kind == QStringLiteral("pin") || kind == QStringLiteral("mark")) {
        QPainterPath pin;
        pin.moveTo(9.0, 16.2);
        pin.cubicTo(6.4, 12.6, 4.2, 10.0, 4.2, 7.1);
        pin.cubicTo(4.2, 4.4, 6.3, 2.4, 9.0, 2.4);
        pin.cubicTo(11.7, 2.4, 13.8, 4.4, 13.8, 7.1);
        pin.cubicTo(13.8, 10.0, 11.6, 12.6, 9.0, 16.2);
        p.drawPath(pin);
        p.drawEllipse(QPointF(9.0, 7.1), 1.7, 1.7);
    } else if (kind == QStringLiteral("walk")) {
        p.drawEllipse(QPointF(9.2, 3.0), 1.7, 1.7);
        p.drawLine(QPointF(9.0, 5.0), QPointF(8.5, 10.0));
        p.drawPolyline(QPolygonF() << QPointF(5.2, 7.6) << QPointF(8.8, 6.6) << QPointF(12.4, 7.8));
        p.drawPolyline(QPolygonF() << QPointF(8.5, 10.0) << QPointF(6.0, 15.6));
        p.drawPolyline(QPolygonF() << QPointF(8.5, 10.0) << QPointF(11.6, 15.6));
    } else if (kind == QStringLiteral("fly")) {
        p.drawPolygon(QPolygonF() << QPointF(2.5, 9.8) << QPointF(15.5, 3.4) << QPointF(11.6, 15.2)
                                  << QPointF(8.4, 10.4));
        p.drawLine(QPointF(8.4, 10.4), QPointF(15.5, 3.4));
    } else {
        p.drawEllipse(QPointF(9, 9), 5.5, 5.5);
    }
    p.end();
    return QIcon(pm);
}

QColor toneColor(const QString& tone)
{
    const Theme& t = studioTheme();
    if (tone == QStringLiteral("accent")) return studioAccent();
    if (tone == QStringLiteral("onAccent")) return studioAccentFg();
    if (tone == QStringLiteral("danger")) return t.danger.isValid() ? t.danger : QColor(QStringLiteral("#ef4a4a"));
    if (tone == QStringLiteral("success")) return t.success.isValid() ? t.success : QColor(QStringLiteral("#2fc46b"));
    return t.textSecondary.isValid() ? t.textSecondary : QColor(QStringLiteral("#a1a1aa"));
}

void setThemedIcon(QAbstractButton* button, const QString& kind, const QString& tone = QStringLiteral("normal"))
{
    if (!button) return;
    button->setProperty("iconKind", kind);
    button->setProperty("iconTone", tone);
    button->setIcon(studioIcon(kind, toneColor(tone), 18));
}

QIcon colorSwatchIcon(const QColor& color, int size = 16)
{
    QPixmap pm(size * 2, size * 2);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(255, 255, 255, 55), 1.0));
    p.setBrush(color);
    p.drawRoundedRect(QRectF(1.5, 1.5, size - 3.0, size - 3.0), 4.0, 4.0);
    p.end();
    return QIcon(pm);
}

QFrame* makeCard(QWidget* parent = nullptr)
{
    auto* frame = new QFrame(parent);
    frame->setProperty("card", true);
    return frame;
}

QLabel* makeSectionTitle(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("pascalPanelTitle"));
    return label;
}

QLabel* makeSectionSubtitle(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("pascalPanelSubtitle"));
    label->setWordWrap(true);
    return label;
}

} // namespace

PascalPage::PascalPage(QWidget* parent)
    : QWidget(parent), doc_(new PascalDocument(this))
{
    setObjectName(QStringLiteral("pascalPage"));
    setMinimumSize(1080, 680);
    setFocusPolicy(Qt::StrongFocus);
    buildUi();
    connectDocument();
    connectSignals();
    updateViewBarDensity();
    applyTheme();
    updateAll();
    connect(&lazycoder::ThemeManager::instance(), &lazycoder::ThemeManager::changed, this, [this]() {
        applyTheme();
    });
}

PascalPage::~PascalPage() = default;

void PascalPage::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    buildTopBar(root);
    buildBody(root);
}

void PascalPage::buildTopBar(QVBoxLayout* root)
{
    auto* bar = new QFrame(this);
    bar->setObjectName(QStringLiteral("pascalTopBar"));
    bar->setFixedHeight(54);
    auto* layout = new QHBoxLayout(bar);
    layout->setContentsMargins(10, 0, 12, 0);
    layout->setSpacing(8);

    backButton_ = new QPushButton(QStringLiteral("Back"), bar);
    backButton_->setObjectName(QStringLiteral("pascalBackButton"));
    backButton_->setProperty("topBarButton", true);
    backButton_->setProperty("compact", true);
    backButton_->setToolTip(QStringLiteral("Return to chat"));
    setThemedIcon(backButton_, QStringLiteral("back"));
    backButton_->setIconSize(QSize(16, 16));
    backButton_->setCursor(Qt::PointingHandCursor);
    connect(backButton_, &QPushButton::clicked, this, &PascalPage::onBack);
    layout->addWidget(backButton_);

    logoBadge_ = new QLabel(QStringLiteral("LC"), bar);
    logoBadge_->setObjectName(QStringLiteral("pascalLogoBadge"));
    logoBadge_->setAlignment(Qt::AlignCenter);
    logoBadge_->setFixedSize(30, 30);
    layout->addWidget(logoBadge_);

    auto* brandBox = new QVBoxLayout();
    brandBox->setContentsMargins(0, 0, 0, 0);
    brandBox->setSpacing(0);
    brandTitle_ = new QLabel(QStringLiteral("LazyCoder Studio"), bar);
    brandTitle_->setObjectName(QStringLiteral("pascalBrandTitle"));
    auto* brandSub = new QLabel(QStringLiteral("3D Architecture & Planning"), bar);
    brandSub->setObjectName(QStringLiteral("pascalBrandSubtitle"));
    brandBox->addWidget(brandTitle_);
    brandBox->addWidget(brandSub);
    layout->addLayout(brandBox);
    layout->addSpacing(6);

    projectNameEdit_ = new QLineEdit(bar);
    projectNameEdit_->setObjectName(QStringLiteral("pascalProjectName"));
    projectNameEdit_->setPlaceholderText(QStringLiteral("Project name"));
    projectNameEdit_->setMaximumWidth(300);
    projectNameEdit_->setMinimumWidth(230);
    projectNameEdit_->setToolTip(QStringLiteral("Rename this project"));
    connect(projectNameEdit_, &QLineEdit::editingFinished, this, [this]() {
        if (!doc_ || updatingUi_) return;
        const QString name = projectNameEdit_->text().trimmed();
        if (name.isEmpty() || name == doc_->scene().name) {
            updateProjectName();
            return;
        }
        PascalSceneData scene = doc_->scene();
        scene.name = name;
        doc_->setScene(scene, true);
        setStatus(QStringLiteral("Project renamed to %1").arg(name));
    });
    layout->addWidget(projectNameEdit_);
    layout->addStretch(1);

    modeGroup_ = new QButtonGroup(this);
    modeGroup_->setExclusive(true);
    auto makeModeButton = [&](const QString& text, const QString& objectName, const QString& mode, const QString& tip) {
        auto* btn = new QPushButton(text, bar);
        btn->setObjectName(objectName);
        btn->setProperty("segmentButton", true);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setToolTip(tip);
        modeGroup_->addButton(btn);
        connect(btn, &QPushButton::clicked, this, [this, mode]() { setViewMode(mode); });
        return btn;
    };
    mode3DButton_ = makeModeButton(QStringLiteral("3D"), QStringLiteral("pascalMode3d"), QStringLiteral("3d"), QStringLiteral("Perspective 3D view"));
    mode2DButton_ = makeModeButton(QStringLiteral("Floor Plan"), QStringLiteral("pascalMode2d"), QStringLiteral("2d"), QStringLiteral("2D floor plan"));
    modeOrthoButton_ = makeModeButton(QStringLiteral("Ortho"), QStringLiteral("pascalModeOrtho"), QStringLiteral("ortho"), QStringLiteral("Orthographic 3D view"));
    auto* modeBox = new QFrame(bar);
    modeBox->setObjectName(QStringLiteral("pascalModeGroup"));
    auto* modeLayout = new QHBoxLayout(modeBox);
    modeLayout->setContentsMargins(3, 3, 3, 3);
    modeLayout->setSpacing(2);
    modeLayout->addWidget(mode3DButton_);
    modeLayout->addWidget(mode2DButton_);
    modeLayout->addWidget(modeOrthoButton_);
    layout->addWidget(modeBox);
    layout->addStretch(1);

    auto makeTopButton = [&](const QString& text, const QString& objectName, const QString& iconKind, const QString& tip) {
        auto* btn = new QToolButton(bar);
        btn->setObjectName(objectName);
        btn->setProperty("topBarButton", true);
        btn->setText(text);
        btn->setToolTip(tip);
        btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        btn->setIconSize(QSize(16, 16));
        btn->setCursor(Qt::PointingHandCursor);
        setThemedIcon(btn, iconKind);
        return btn;
    };
    undoButton_ = makeTopButton(QStringLiteral("Undo"), QStringLiteral("pascalUndoButton"), QStringLiteral("undo"), QStringLiteral("Undo (Ctrl+Z)"));
    redoButton_ = makeTopButton(QStringLiteral("Redo"), QStringLiteral("pascalRedoButton"), QStringLiteral("redo"), QStringLiteral("Redo (Ctrl+Shift+Z)"));
    saveButton_ = makeTopButton(QStringLiteral("Save"), QStringLiteral("pascalSaveButton"), QStringLiteral("save"), QStringLiteral("Save scene as JSON (Ctrl+S)"));
    openButton_ = makeTopButton(QStringLiteral("Open"), QStringLiteral("pascalOpenButton"), QStringLiteral("open"), QStringLiteral("Open a LazyCoder Studio scene (Ctrl+O)"));
    exportButton_ = makeTopButton(QStringLiteral("Export"), QStringLiteral("pascalExportButton"), QStringLiteral("export"), QStringLiteral("Export scene"));
    newButton_ = makeTopButton(QStringLiteral("New"), QStringLiteral("pascalNewButton"), QStringLiteral("plus"), QStringLiteral("Start a new scene or template"));
    exportButton_->setPopupMode(QToolButton::InstantPopup);
    newButton_->setPopupMode(QToolButton::InstantPopup);

    auto* exportMenu = new QMenu(exportButton_);
    exportMenu->addAction(QStringLiteral("Scene JSON…"), this, &PascalPage::onExportJson);
    exportMenu->addAction(QStringLiteral("3D Model OBJ…"), this, &PascalPage::onExportObj);
    exportMenu->addAction(QStringLiteral("Floor Plan SVG…"), this, &PascalPage::onExportSvg);
    exportMenu->addAction(QStringLiteral("Viewport PNG…"), this, &PascalPage::onExportPng);
    exportButton_->setMenu(exportMenu);

    auto* newMenu = new QMenu(newButton_);
    newMenu->addAction(QStringLiteral("Blank scene"), this, &PascalPage::onNewBlank);
    newMenu->addSeparator();
    for (const QString& id : pascalBuildingTemplates()) {
        newMenu->addAction(pascalTemplateLabel(id), this, [this, id]() { onTemplateClicked(id); });
    }
    newButton_->setMenu(newMenu);

    connect(undoButton_, &QToolButton::clicked, this, &PascalPage::onUndo);
    connect(redoButton_, &QToolButton::clicked, this, &PascalPage::onRedo);
    connect(saveButton_, &QToolButton::clicked, this, &PascalPage::onSave);
    connect(openButton_, &QToolButton::clicked, this, &PascalPage::onOpen);

    layout->addWidget(undoButton_);
    layout->addWidget(redoButton_);
    layout->addWidget(saveButton_);
    layout->addWidget(openButton_);
    layout->addWidget(exportButton_);
    layout->addWidget(newButton_);
    root->addWidget(bar);
}

void PascalPage::buildBody(QVBoxLayout* root)
{
    auto* body = new QWidget(this);
    body->setObjectName(QStringLiteral("pascalBody"));
    auto* layout = new QHBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(buildRail());
    layout->addWidget(buildLeftPanel());
    layout->addWidget(buildCenter(), 1);
    layout->addWidget(buildRightPanel());
    root->addWidget(body, 1);
}

QWidget* PascalPage::buildRail()
{
    auto* rail = new QFrame(this);
    rail->setObjectName(QStringLiteral("pascalRail"));
    rail->setFixedWidth(64);
    auto* layout = new QVBoxLayout(rail);
    layout->setContentsMargins(4, 10, 4, 10);
    layout->setSpacing(4);
    railGroup_ = new QButtonGroup(this);
    railGroup_->setExclusive(true);
    struct RailDef { QString key; QString label; QString icon; QString tip; };
    const QVector<RailDef> defs{
        {QStringLiteral("build"), QStringLiteral("Build"), QStringLiteral("wall"), QStringLiteral("Build tools")},
        {QStringLiteral("items"), QStringLiteral("Items"), QStringLiteral("furniture"), QStringLiteral("Furniture & fixtures")},
        {QStringLiteral("site"), QStringLiteral("Site"), QStringLiteral("site"), QStringLiteral("Site & landscape")},
        {QStringLiteral("paint"), QStringLiteral("Paint"), QStringLiteral("paint"), QStringLiteral("Materials")},
        {QStringLiteral("levels"), QStringLiteral("Levels"), QStringLiteral("layers"), QStringLiteral("Levels")},
        {QStringLiteral("scenes"), QStringLiteral("Scenes"), QStringLiteral("template"), QStringLiteral("Templates")},
        {QStringLiteral("ai"), QStringLiteral("AI"), QStringLiteral("sparkles"), QStringLiteral("AI Planner")},
    };
    for (const RailDef& def : defs) {
        auto* btn = new QToolButton(rail);
        btn->setObjectName(QStringLiteral("pascalRail%1").arg(def.label));
        btn->setProperty("railButton", true);
        btn->setText(def.label);
        btn->setToolTip(def.tip);
        btn->setCheckable(true);
        btn->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        btn->setIconSize(QSize(20, 20));
        btn->setFixedSize(56, 54);
        btn->setCursor(Qt::PointingHandCursor);
        setThemedIcon(btn, def.icon, def.key == QStringLiteral("ai") ? QStringLiteral("accent") : QStringLiteral("normal"));
        railGroup_->addButton(btn);
        railButtons_.insert(def.key, btn);
        connect(btn, &QToolButton::clicked, this, [this, key = def.key]() { onPanelButton(key); });
        layout->addWidget(btn, 0, Qt::AlignHCenter);
    }
    layout->addStretch(1);
    auto* help = new QLabel(QStringLiteral("?"), rail);
    help->setObjectName(QStringLiteral("pascalRailHelp"));
    help->setAlignment(Qt::AlignCenter);
    help->setFixedSize(26, 26);
    help->setToolTip(QStringLiteral("LazyCoder Studio · native Qt6 architecture editor"));
    layout->addWidget(help, 0, Qt::AlignHCenter);
    return rail;
}

QWidget* PascalPage::buildLeftPanel()
{
    auto* panel = new QFrame(this);
    panel->setObjectName(QStringLiteral("pascalLeftPanel"));
    panel->setFixedWidth(286);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    panelStack_ = new QStackedWidget(panel);
    panelStack_->setObjectName(QStringLiteral("pascalPanelStack"));
    panelStack_->addWidget(buildBuildPanel());
    panelStack_->addWidget(buildItemsPanel());
    panelStack_->addWidget(buildSitePanel());
    panelStack_->addWidget(buildPaintPanel());
    panelStack_->addWidget(buildLevelsPanel());
    panelStack_->addWidget(buildScenesPanel());
    panelStack_->addWidget(buildAiPanel());
    layout->addWidget(panelStack_);
    return panel;
}

QWidget* PascalPage::buildBuildPanel()
{
    auto* w = new QWidget();
    w->setObjectName(QStringLiteral("pascalPanelBuild"));
    auto* layout = new QVBoxLayout(w);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(9);
    layout->addWidget(makeSectionTitle(QStringLiteral("Build"), w));
    layout->addWidget(makeSectionSubtitle(QStringLiteral("Draw walls, rooms and openings. Pick a tool, then work directly in the viewport."), w));

    auto* card = makeCard(w);
    auto* cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(10, 9, 10, 9);
    cardLayout->setSpacing(4);
    auto* cardTitle = new QLabel(QStringLiteral("Quick start"), card);
    cardTitle->setObjectName(QStringLiteral("pascalCardTitle"));
    auto* cardBody = new QLabel(QStringLiteral("Choose a tool below, or let the AI Planner turn a short brief into a complete building."), card);
    cardBody->setObjectName(QStringLiteral("pascalCardBody"));
    cardBody->setWordWrap(true);
    cardLayout->addWidget(cardTitle);
    cardLayout->addWidget(cardBody);
    auto* aiJump = new QPushButton(QStringLiteral("Open AI Planner"), card);
    aiJump->setObjectName(QStringLiteral("pascalOpenAiPanel"));
    aiJump->setProperty("compact", true);
    aiJump->setCursor(Qt::PointingHandCursor);
    setThemedIcon(aiJump, QStringLiteral("sparkles"), QStringLiteral("accent"));
    connect(aiJump, &QPushButton::clicked, this, [this]() { onPanelButton(QStringLiteral("ai")); });
    cardLayout->addWidget(aiJump, 0, Qt::AlignLeft);
    layout->addWidget(card);

    auto* toolsLabel = new QLabel(QStringLiteral("Structure & editing"), w);
    toolsLabel->setObjectName(QStringLiteral("pascalFieldLabel"));
    layout->addWidget(toolsLabel);

    auto* grid = new QGridLayout();
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(7);
    grid->setVerticalSpacing(7);
    struct ToolDef { QString tool; QString label; QString icon; };
    const QVector<ToolDef> tools{
        {QStringLiteral("select"), QStringLiteral("Select"), QStringLiteral("select")},
        {QStringLiteral("wall"), QStringLiteral("Wall"), QStringLiteral("wall")},
        {QStringLiteral("room"), QStringLiteral("Room"), QStringLiteral("room")},
        {QStringLiteral("slab"), QStringLiteral("Slab"), QStringLiteral("slab")},
        {QStringLiteral("roof"), QStringLiteral("Roof"), QStringLiteral("roof")},
        {QStringLiteral("door"), QStringLiteral("Door"), QStringLiteral("door")},
        {QStringLiteral("window"), QStringLiteral("Window"), QStringLiteral("window")},
        {QStringLiteral("column"), QStringLiteral("Column"), QStringLiteral("column")},
        {QStringLiteral("stair"), QStringLiteral("Stair"), QStringLiteral("stair")},
        {QStringLiteral("fence"), QStringLiteral("Fence"), QStringLiteral("fence")},
        {QStringLiteral("tree"), QStringLiteral("Tree"), QStringLiteral("tree")},
        {QStringLiteral("measure"), QStringLiteral("Measure"), QStringLiteral("measure")},
        {QStringLiteral("paint"), QStringLiteral("Paint"), QStringLiteral("paint")},
        {QStringLiteral("delete"), QStringLiteral("Delete"), QStringLiteral("delete")},
    };
    int index = 0;
    for (const ToolDef& def : tools) {
        auto* btn = new QPushButton(def.label, w);
        btn->setObjectName(QStringLiteral("pascalTool_%1").arg(def.tool));
        btn->setProperty("toolButton", true);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setIconSize(QSize(17, 17));
        btn->setMinimumHeight(36);
        setThemedIcon(btn, def.icon);
        btn->setToolTip(QStringLiteral("%1 tool").arg(def.label));
        connect(btn, &QPushButton::clicked, this, [this, t = def.tool]() { setActiveTool(t); });
        toolButtons_.insert(def.tool, btn);
        grid->addWidget(btn, index / 2, index % 2);
        ++index;
    }
    layout->addLayout(grid);

    buildHintLabel_ = new QLabel(QStringLiteral("Tip: select an element in the viewport to edit its size, position and material in the Inspector."), w);
    buildHintLabel_->setObjectName(QStringLiteral("pascalBuildHint"));
    buildHintLabel_->setWordWrap(true);
    layout->addWidget(buildHintLabel_);
    layout->addStretch(1);
    return w;
}

QWidget* PascalPage::buildItemsPanel()
{
    auto* w = new QWidget();
    w->setObjectName(QStringLiteral("pascalPanelItems"));
    auto* layout = new QVBoxLayout(w);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(9);
    layout->addWidget(makeSectionTitle(QStringLiteral("Items"), w));
    layout->addWidget(makeSectionSubtitle(QStringLiteral("Furniture and fixtures. Pick an item, then click in the viewport to place it."), w));

    itemSearch_ = new QLineEdit(w);
    itemSearch_->setObjectName(QStringLiteral("pascalItemSearch"));
    itemSearch_->setPlaceholderText(QStringLiteral("Search furniture…"));
    itemSearch_->setClearButtonEnabled(true);
    connect(itemSearch_, &QLineEdit::textChanged, this, [this]() { updateItemsList(); });
    layout->addWidget(itemSearch_);

    itemCategory_ = new QComboBox(w);
    itemCategory_->setObjectName(QStringLiteral("pascalItemCategory"));
    itemCategory_->addItems(pascalCatalogCategories());
    connect(itemCategory_, &QComboBox::currentIndexChanged, this, [this]() { updateItemsList(); });
    layout->addWidget(itemCategory_);

    itemList_ = new QListWidget(w);
    itemList_->setObjectName(QStringLiteral("pascalItemList"));
    itemList_->setSelectionMode(QAbstractItemView::SingleSelection);
    itemList_->setIconSize(QSize(22, 22));
    itemList_->setSpacing(2);
    itemList_->setUniformItemSizes(false);
    connect(itemList_, &QListWidget::itemSelectionChanged, this, &PascalPage::onItemSelectionChanged);
    connect(itemList_, &QListWidget::itemClicked, this, [this](QListWidgetItem*) { onItemSelectionChanged(); });
    layout->addWidget(itemList_, 1);

    itemDetailLabel_ = new QLabel(QStringLiteral("Select an item to place it in your scene."), w);
    itemDetailLabel_->setObjectName(QStringLiteral("pascalItemDetail"));
    itemDetailLabel_->setWordWrap(true);
    layout->addWidget(itemDetailLabel_);
    return w;
}

QWidget* PascalPage::buildSitePanel()
{
    auto* w = new QWidget();
    w->setObjectName(QStringLiteral("pascalPanelSite"));
    auto* layout = new QVBoxLayout(w);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(9);
    layout->addWidget(makeSectionTitle(QStringLiteral("Site"), w));
    layout->addWidget(makeSectionSubtitle(QStringLiteral("Shape the landscape and outdoor spaces around your building."), w));

    auto makeAction = [&](const QString& text, const QString& objectName, const QString& icon, const QString& tip, const QString& tool, const QString& editPrompt) {
        auto* btn = new QPushButton(text, w);
        btn->setObjectName(objectName);
        btn->setProperty("toolButton", true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setIconSize(QSize(17, 17));
        btn->setMinimumHeight(36);
        btn->setToolTip(tip);
        setThemedIcon(btn, icon);
        connect(btn, &QPushButton::clicked, this, [this, tool, editPrompt]() {
            if (!tool.isEmpty()) {
                setActiveTool(tool);
                setStatus(QStringLiteral("%1 tool active").arg(PascalViewport::toolDisplayName(tool)));
            } else if (!editPrompt.isEmpty()) {
                applyPrompt(editPrompt);
            }
        });
        layout->addWidget(btn);
    };
    makeAction(QStringLiteral("Place tree"), QStringLiteral("pascalSiteTree"), QStringLiteral("tree"), QStringLiteral("Plant a tree"), QStringLiteral("tree"), QString());
    makeAction(QStringLiteral("Draw fence"), QStringLiteral("pascalSiteFence"), QStringLiteral("fence"), QStringLiteral("Draw fence segments"), QStringLiteral("fence"), QString());
    auto* divider = new QFrame(w);
    divider->setObjectName(QStringLiteral("pascalDivider"));
    divider->setFixedHeight(1);
    layout->addWidget(divider);
    auto* quickLabel = new QLabel(QStringLiteral("Quick additions"), w);
    quickLabel->setObjectName(QStringLiteral("pascalFieldLabel"));
    layout->addWidget(quickLabel);
    makeAction(QStringLiteral("Add swimming pool"), QStringLiteral("pascalSitePool"), QStringLiteral("slab"), QStringLiteral("Add a pool and deck beside the building"), QString(), QStringLiteral("add a swimming pool"));
    makeAction(QStringLiteral("Add garden & trees"), QStringLiteral("pascalSiteGarden"), QStringLiteral("tree"), QStringLiteral("Add trees, planters and a boundary fence"), QString(), QStringLiteral("add a garden with trees"));
    makeAction(QStringLiteral("Add patio deck"), QStringLiteral("pascalSitePatio"), QStringLiteral("slab"), QStringLiteral("Add an outdoor dining deck"), QString(), QStringLiteral("add a patio deck"));
    makeAction(QStringLiteral("Add detached garage"), QStringLiteral("pascalSiteGarage"), QStringLiteral("fence"), QStringLiteral("Add a garage with a car"), QString(), QStringLiteral("add a garage"));
    makeAction(QStringLiteral("Add balcony"), QStringLiteral("pascalSiteBalcony"), QStringLiteral("room"), QStringLiteral("Add a balcony with seating"), QString(), QStringLiteral("add a balcony"));
    layout->addStretch(1);
    return w;
}

QWidget* PascalPage::buildPaintPanel()
{
    auto* w = new QWidget();
    w->setObjectName(QStringLiteral("pascalPanelPaint"));
    auto* layout = new QVBoxLayout(w);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(9);
    layout->addWidget(makeSectionTitle(QStringLiteral("Paint"), w));
    layout->addWidget(makeSectionSubtitle(QStringLiteral("Choose a material, then click any wall, floor, roof or furniture piece in the viewport."), w));
    paintCurrentLabel_ = new QLabel(QStringLiteral("Active material: Plaster White"), w);
    paintCurrentLabel_->setObjectName(QStringLiteral("pascalPaintCurrent"));
    paintCurrentLabel_->setWordWrap(true);
    layout->addWidget(paintCurrentLabel_);

    auto* scroll = new QScrollArea(w);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setObjectName(QStringLiteral("pascalPaintScroll"));
    auto* content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("pascalPaintContent"));
    auto* grid = new QGridLayout(content);
    grid->setContentsMargins(0, 0, 2, 0);
    grid->setHorizontalSpacing(7);
    grid->setVerticalSpacing(7);
    int idx = 0;
    for (const PascalMaterial& mat : pascalMaterials()) {
        auto* btn = new QPushButton(mat.name, content);
        btn->setObjectName(QStringLiteral("pascalPaint_%1").arg(mat.id));
        btn->setProperty("swatchButton", true);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setIcon(colorSwatchIcon(mat.color, 16));
        btn->setIconSize(QSize(16, 16));
        btn->setMinimumHeight(34);
        btn->setToolTip(QStringLiteral("%1 · %2").arg(mat.name, mat.category));
        connect(btn, &QPushButton::clicked, this, [this, id = mat.id]() {
            viewport_->setPaintMaterial(id);
            updatePaintSwatches();
            setActiveTool(QStringLiteral("paint"));
            setStatus(QStringLiteral("Paint material: %1 — click an element in the viewport").arg(pascalMaterial(id).name));
        });
        paintButtons_.insert(mat.id, btn);
        grid->addWidget(btn, idx / 2, idx % 2);
        ++idx;
    }
    grid->setRowStretch(idx / 2 + 1, 1);
    scroll->setWidget(content);
    layout->addWidget(scroll, 1);
    return w;
}

QWidget* PascalPage::buildLevelsPanel()
{
    auto* w = new QWidget();
    w->setObjectName(QStringLiteral("pascalPanelLevels"));
    auto* layout = new QVBoxLayout(w);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(9);
    layout->addWidget(makeSectionTitle(QStringLiteral("Levels"), w));
    layout->addWidget(makeSectionSubtitle(QStringLiteral("Manage floors. The selected level is the active drawing plane in 2D and 3D."), w));

    levelList_ = new QListWidget(w);
    levelList_->setObjectName(QStringLiteral("pascalLevelList"));
    levelList_->setSelectionMode(QAbstractItemView::SingleSelection);
    levelList_->setSpacing(2);
    connect(levelList_, &QListWidget::currentRowChanged, this, &PascalPage::onLevelSelected);
    layout->addWidget(levelList_, 1);

    auto* row = new QHBoxLayout();
    row->setSpacing(7);
    auto* addBtn = new QPushButton(QStringLiteral("Add level"), w);
    addBtn->setObjectName(QStringLiteral("pascalAddLevel"));
    addBtn->setProperty("toolButton", true);
    setThemedIcon(addBtn, QStringLiteral("plus"));
    addBtn->setCursor(Qt::PointingHandCursor);
    connect(addBtn, &QPushButton::clicked, this, &PascalPage::onAddLevel);
    auto* removeBtn = new QPushButton(QStringLiteral("Remove"), w);
    removeBtn->setObjectName(QStringLiteral("pascalRemoveLevel"));
    removeBtn->setProperty("toolButton", true);
    removeBtn->setProperty("danger", true);
    setThemedIcon(removeBtn, QStringLiteral("delete"), QStringLiteral("danger"));
    removeBtn->setCursor(Qt::PointingHandCursor);
    connect(removeBtn, &QPushButton::clicked, this, &PascalPage::onRemoveLevel);
    row->addWidget(addBtn);
    row->addWidget(removeBtn);
    layout->addLayout(row);

    levelStatsLabel_ = new QLabel(w);
    levelStatsLabel_->setObjectName(QStringLiteral("pascalLevelStats"));
    levelStatsLabel_->setWordWrap(true);
    layout->addWidget(levelStatsLabel_);
    return w;
}

QWidget* PascalPage::buildScenesPanel()
{
    auto* w = new QWidget();
    w->setObjectName(QStringLiteral("pascalPanelScenes"));
    auto* layout = new QVBoxLayout(w);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(9);
    layout->addWidget(makeSectionTitle(QStringLiteral("Scenes"), w));
    layout->addWidget(makeSectionSubtitle(QStringLiteral("Start from a carefully furnished LazyCoder Studio template, then customise it."), w));

    auto* scroll = new QScrollArea(w);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setObjectName(QStringLiteral("pascalScenesScroll"));
    auto* content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("pascalScenesContent"));
    auto* vbox = new QVBoxLayout(content);
    vbox->setContentsMargins(0, 0, 2, 0);
    vbox->setSpacing(7);

    struct TemplateDef { QString id; QString title; QString detail; QString prompt; };
    const QVector<TemplateDef> templates{
        {QStringLiteral("house"), QStringLiteral("Family house"), QStringLiteral("3 bedrooms · living · kitchen · garden"), QStringLiteral("Design a modern 3-bedroom family house with a garden and patio")},
        {QStringLiteral("apartment"), QStringLiteral("City apartment"), QStringLiteral("2 bedrooms · open living · kitchen"), QStringLiteral("Design a modern city apartment with 2 bedrooms and an open living space")},
        {QStringLiteral("villa"), QStringLiteral("Luxury villa"), QStringLiteral("2 storeys · 6 bedrooms · pool · garden"), QStringLiteral("Design a luxury two-storey villa with a pool, garden and 6 bedrooms")},
        {QStringLiteral("office"), QStringLiteral("Modern office"), QStringLiteral("Open workspace · meetings · reception"), QStringLiteral("Design a modern open-plan office with meeting rooms, reception and pantry")},
        {QStringLiteral("cafe"), QStringLiteral("Boutique cafe"), QStringLiteral("Dining area · bar · kitchen · patio"), QStringLiteral("Design a boutique cafe with a bar, dining area, kitchen and outdoor patio")},
        {QStringLiteral("clinic"), QStringLiteral("Medical clinic"), QStringLiteral("4 consult rooms · waiting · pharmacy"), QStringLiteral("Design a modern medical clinic with 4 consult rooms, waiting area and pharmacy")},
        {QStringLiteral("school"), QStringLiteral("School"), QStringLiteral("3 classrooms · lab · library · cafeteria"), QStringLiteral("Design a modern school with 3 classrooms, science lab, library and cafeteria")},
        {QStringLiteral("retail"), QStringLiteral("Retail store"), QStringLiteral("Retail floor · stockroom · office"), QStringLiteral("Design a modern retail boutique store with display floor and stockroom")},
        {QStringLiteral("studio"), QStringLiteral("Creative studio"), QStringLiteral("Open studio · meeting · kitchenette"), QStringLiteral("Design a creative studio workspace with an open studio, meeting room and kitchenette")},
    };
    for (const TemplateDef& def : templates) {
        auto* btn = new QPushButton(content);
        btn->setObjectName(QStringLiteral("pascalTemplate_%1").arg(def.id));
        btn->setProperty("templateCard", true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setMinimumHeight(54);
        btn->setText(QStringLiteral("%1\n%2").arg(def.title, def.detail));
        btn->setIcon(studioIcon(QStringLiteral("template"), toneColor(QStringLiteral("accent")), 20));
        btn->setIconSize(QSize(20, 20));
        connect(btn, &QPushButton::clicked, this, [this, id = def.id]() { onTemplateClicked(id); });
        templateButtons_.insert(def.id, btn);
        vbox->addWidget(btn);
    }
    vbox->addStretch(1);
    scroll->setWidget(content);
    layout->addWidget(scroll, 1);

    auto* row = new QHBoxLayout();
    row->setSpacing(7);
    auto* saveBtn = new QPushButton(QStringLiteral("Save scene"), w);
    saveBtn->setObjectName(QStringLiteral("pascalSceneSave"));
    saveBtn->setProperty("toolButton", true);
    setThemedIcon(saveBtn, QStringLiteral("save"));
    connect(saveBtn, &QPushButton::clicked, this, &PascalPage::onSave);
    auto* openBtn = new QPushButton(QStringLiteral("Open scene"), w);
    openBtn->setObjectName(QStringLiteral("pascalSceneOpen"));
    openBtn->setProperty("toolButton", true);
    setThemedIcon(openBtn, QStringLiteral("open"));
    connect(openBtn, &QPushButton::clicked, this, &PascalPage::onOpen);
    row->addWidget(saveBtn);
    row->addWidget(openBtn);
    layout->addLayout(row);
    return w;
}

QWidget* PascalPage::buildAiPanel()
{
    auto* w = new QWidget();
    w->setObjectName(QStringLiteral("pascalPanelAi"));
    auto* layout = new QVBoxLayout(w);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(9);
    layout->addWidget(makeSectionTitle(QStringLiteral("AI Planner"), w));
    layout->addWidget(makeSectionSubtitle(QStringLiteral("Describe your project in plain language. LazyCoder Studio creates a furnished plan you can refine with short follow-ups."), w));

    aiMarkCard_ = new QFrame(w);
    aiMarkCard_->setObjectName(QStringLiteral("pascalAiMarkCard"));
    aiMarkCard_->setProperty("markCard", true);
    auto* markLayout = new QVBoxLayout(aiMarkCard_);
    markLayout->setContentsMargins(9, 8, 9, 8);
    markLayout->setSpacing(6);
    auto* markHeader = new QHBoxLayout();
    markHeader->setSpacing(6);
    aiMarkLabel_ = new QLabel(aiMarkCard_);
    aiMarkLabel_->setObjectName(QStringLiteral("pascalAiMarkLabel"));
    aiMarkLabel_->setWordWrap(true);
    aiMarkClearButton_ = new QPushButton(QStringLiteral("Clear"), aiMarkCard_);
    aiMarkClearButton_->setObjectName(QStringLiteral("pascalAiMarkClear"));
    aiMarkClearButton_->setProperty("toolButton", true);
    aiMarkClearButton_->setCursor(Qt::PointingHandCursor);
    aiMarkClearButton_->setFixedHeight(26);
    connect(aiMarkClearButton_, &QPushButton::clicked, this, [this]() {
        if (viewport_) viewport_->clearMark();
    });
    markHeader->addWidget(aiMarkLabel_, 1);
    markHeader->addWidget(aiMarkClearButton_);
    markLayout->addLayout(markHeader);
    aiMarkDetail_ = new QLabel(aiMarkCard_);
    aiMarkDetail_->setObjectName(QStringLiteral("pascalAiMarkDetail"));
    aiMarkDetail_->setWordWrap(true);
    markLayout->addWidget(aiMarkDetail_);
    auto* markGrid = new QGridLayout();
    markGrid->setContentsMargins(0, 0, 0, 0);
    markGrid->setHorizontalSpacing(5);
    markGrid->setVerticalSpacing(5);
    for (int i = 0; i < 4; ++i) {
        auto* chip = new QPushButton(aiMarkCard_);
        chip->setObjectName(QStringLiteral("pascalAiMarkSuggestion%1").arg(i));
        chip->setProperty("chipButton", true);
        chip->setCursor(Qt::PointingHandCursor);
        chip->setMinimumHeight(28);
        chip->setVisible(false);
        connect(chip, &QPushButton::clicked, this, [this, chip]() {
            if (!aiPromptEdit_) return;
            aiPromptEdit_->setPlainText(chip->text());
            onAiSend();
        });
        aiMarkSuggestionButtons_.append(chip);
        markGrid->addWidget(chip, i, 0);
    }
    markLayout->addLayout(markGrid);
    aiMarkCard_->setVisible(false);
    layout->addWidget(aiMarkCard_);

    aiPromptEdit_ = new QPlainTextEdit(w);
    aiPromptEdit_->setObjectName(QStringLiteral("pascalAiPrompt"));
    aiPromptEdit_->setPlaceholderText(QStringLiteral("e.g. Design a modern 3-bedroom house with a garden, patio and pool"));
    aiPromptEdit_->setFixedHeight(108);
    layout->addWidget(aiPromptEdit_);

    aiSendButton_ = new QPushButton(QStringLiteral("Generate plan"), w);
    aiSendButton_->setObjectName(QStringLiteral("pascalAiSend"));
    aiSendButton_->setProperty("primaryButton", true);
    aiSendButton_->setCursor(Qt::PointingHandCursor);
    setThemedIcon(aiSendButton_, QStringLiteral("sparkles"), QStringLiteral("onAccent"));
    connect(aiSendButton_, &QPushButton::clicked, this, &PascalPage::onAiSend);
    layout->addWidget(aiSendButton_);

    aiEditButton_ = new QPushButton(QStringLiteral("Refine current plan"), w);
    aiEditButton_->setObjectName(QStringLiteral("pascalAiEdit"));
    aiEditButton_->setProperty("toolButton", true);
    aiEditButton_->setCursor(Qt::PointingHandCursor);
    setThemedIcon(aiEditButton_, QStringLiteral("sparkles"), QStringLiteral("accent"));
    connect(aiEditButton_, &QPushButton::clicked, this, &PascalPage::onPlanApply);
    layout->addWidget(aiEditButton_);

    auto* sugLabel = new QLabel(QStringLiteral("Try a brief"), w);
    sugLabel->setObjectName(QStringLiteral("pascalFieldLabel"));
    layout->addWidget(sugLabel);
    struct Suggestion { QString id; QString label; QString prompt; };
    const QVector<Suggestion> suggestions{
        {QStringLiteral("House"), QStringLiteral("Modern 3-bedroom house with a garden"), QStringLiteral("Design a modern 3-bedroom family house with a garden and patio")},
        {QStringLiteral("Cafe"), QStringLiteral("Boutique cafe with a patio"), QStringLiteral("Design a boutique cafe with a bar, dining area, kitchen and outdoor patio")},
        {QStringLiteral("Office"), QStringLiteral("Two-storey office for 30 people"), QStringLiteral("Design a modern two-storey office with open workspace, meeting rooms and reception")},
        {QStringLiteral("Villa"), QStringLiteral("Luxury villa with pool"), QStringLiteral("Design a luxury two-storey villa with a pool, garden and 6 bedrooms")},
        {QStringLiteral("Clinic"), QStringLiteral("Medical clinic with 4 consult rooms"), QStringLiteral("Design a modern medical clinic with 4 consult rooms, waiting area and pharmacy")},
    };
    for (const Suggestion& s : suggestions) {
        auto* chip = new QPushButton(s.label, w);
        chip->setObjectName(QStringLiteral("pascalAiSuggestion%1").arg(s.id));
        chip->setProperty("chipButton", true);
        chip->setCursor(Qt::PointingHandCursor);
        chip->setToolTip(s.prompt);
        connect(chip, &QPushButton::clicked, this, [this, prompt = s.prompt]() {
            aiPromptEdit_->setPlainText(prompt);
            onAiSend();
        });
        layout->addWidget(chip);
    }

    aiStatusLabel_ = new QLabel(QStringLiteral("Ready to plan"), w);
    aiStatusLabel_->setObjectName(QStringLiteral("pascalAiStatus"));
    aiStatusLabel_->setWordWrap(true);
    layout->addWidget(aiStatusLabel_);

    aiOutputLabel_ = new QLabel(w);
    aiOutputLabel_->setObjectName(QStringLiteral("pascalAiOutput"));
    aiOutputLabel_->setWordWrap(true);
    aiOutputLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    aiOutputLabel_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    layout->addWidget(aiOutputLabel_, 1);
    return w;
}

QWidget* PascalPage::buildCenter()
{
    auto* center = new QWidget(this);
    center->setObjectName(QStringLiteral("pascalCenter"));
    auto* layout = new QVBoxLayout(center);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(buildViewBar());

    viewportHost_ = new QWidget(center);
    viewportHost_->setObjectName(QStringLiteral("pascalViewportHost"));
    auto* hostLayout = new QVBoxLayout(viewportHost_);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(0);
    viewport_ = new PascalViewport(doc_, viewportHost_);
    viewport_->setObjectName(QStringLiteral("pascalViewport"));
    viewport_->installEventFilter(this);
    hostLayout->addWidget(viewport_);
    layout->addWidget(viewportHost_, 1);
    layout->addWidget(buildStatusBar());

    dock_ = new QFrame(viewport_);
    dock_->setObjectName(QStringLiteral("pascalDock"));
    dock_->setProperty("dock", true);
    auto* dockLayout = new QHBoxLayout(dock_);
    dockLayout->setContentsMargins(6, 5, 6, 5);
    dockLayout->setSpacing(3);
    dockGroup_ = new QButtonGroup(this);
    dockGroup_->setExclusive(true);
    struct DockDef { QString tool; QString label; QString icon; };
    const QVector<DockDef> defs{
        {QStringLiteral("select"), QStringLiteral("Select"), QStringLiteral("select")},
        {QStringLiteral("delete"), QStringLiteral("Delete"), QStringLiteral("delete")},
        {QStringLiteral("measure"), QStringLiteral("Measure"), QStringLiteral("measure")},
        {QStringLiteral("paint"), QStringLiteral("Paint"), QStringLiteral("paint")},
        {QStringLiteral("mark"), QStringLiteral("Mark"), QStringLiteral("pin")},
        {QStringLiteral("orbit"), QStringLiteral("Orbit"), QStringLiteral("orbit")},
        {QStringLiteral("pan"), QStringLiteral("Pan"), QStringLiteral("pan")},
    };
    for (const DockDef& def : defs) {
        auto* btn = new QPushButton(def.label, dock_);
        btn->setObjectName(QStringLiteral("pascalDock%1").arg(def.label));
        btn->setProperty("dockButton", true);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setIconSize(QSize(16, 16));
        btn->setMinimumHeight(32);
        btn->setToolTip(QStringLiteral("%1 tool").arg(def.label));
        setThemedIcon(btn, def.icon);
        connect(btn, &QPushButton::clicked, this, [this, t = def.tool]() { setActiveTool(t); });
        dockGroup_->addButton(btn);
        dockButtons_.insert(def.tool, btn);
        dockLayout->addWidget(btn);
    }
    auto* cameraDivider = new QFrame(dock_);
    cameraDivider->setObjectName(QStringLiteral("pascalVerticalDivider"));
    cameraDivider->setFixedSize(1, 20);
    dockLayout->addSpacing(3);
    dockLayout->addWidget(cameraDivider);
    dockLayout->addSpacing(3);
    auto makeCameraDockButton = [&](const QString& label, const QString& objectName, const QString& icon, const QString& tip) {
        auto* btn = new QPushButton(label, dock_);
        btn->setObjectName(objectName);
        btn->setProperty("dockButton", true);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setIconSize(QSize(16, 16));
        btn->setMinimumHeight(32);
        btn->setToolTip(tip);
        setThemedIcon(btn, icon);
        dockLayout->addWidget(btn);
        return btn;
    };
    walkButton_ = makeCameraDockButton(QStringLiteral("Walk"), QStringLiteral("pascalWalkButton"), QStringLiteral("walk"),
                                       QStringLiteral("First-person walk through the house (WASD, drag to look, M to mark)"));
    flyButton_ = makeCameraDockButton(QStringLiteral("Roam"), QStringLiteral("pascalFlyButton"), QStringLiteral("fly"),
                                      QStringLiteral("Free-roam fly camera through the house (WASD, Q/E or Space/Ctrl, M to mark)"));
    connect(walkButton_, &QPushButton::clicked, this, [this](bool checked) {
        if (!viewport_) return;
        if (checked) viewport_->setCameraMode(QStringLiteral("walk"));
        else if (viewport_->cameraMode() == QStringLiteral("walk")) viewport_->setCameraMode(QStringLiteral("orbit"));
    });
    connect(flyButton_, &QPushButton::clicked, this, [this](bool checked) {
        if (!viewport_) return;
        if (checked) viewport_->setCameraMode(QStringLiteral("fly"));
        else if (viewport_->cameraMode() == QStringLiteral("fly")) viewport_->setCameraMode(QStringLiteral("orbit"));
    });
    dock_->adjustSize();
    dock_->raise();
    return center;
}

QWidget* PascalPage::buildViewBar()
{
    auto* bar = new QFrame(this);
    bar->setObjectName(QStringLiteral("pascalViewBar"));
    bar->setFixedHeight(42);
    auto* layout = new QHBoxLayout(bar);
    layout->setContentsMargins(10, 0, 8, 0);
    layout->setSpacing(5);

    levelCombo_ = new QComboBox(bar);
    levelCombo_->setObjectName(QStringLiteral("pascalLevelCombo"));
    levelCombo_->setMinimumWidth(150);
    levelCombo_->setMaximumWidth(172);
    levelCombo_->setToolTip(QStringLiteral("Active level"));
    levelCombo_->setToolTip(QStringLiteral("Active level"));
    connect(levelCombo_, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (updatingUi_ || !doc_ || index < 0) return;
        doc_->setActiveLevel(index);
        setStatus(QStringLiteral("Active level: %1").arg(doc_->activeLevel().name));
    });
    layout->addWidget(levelCombo_);

    auto* divider = new QFrame(bar);
    divider->setObjectName(QStringLiteral("pascalVerticalDivider"));
    divider->setFixedSize(1, 20);
    layout->addSpacing(2);
    layout->addWidget(divider);
    layout->addSpacing(2);

    auto makeToggle = [&](const QString& text, const QString& objectName, const QString& icon, const QString& tip) {
        auto* btn = new QPushButton(text, bar);
        btn->setObjectName(objectName);
        btn->setProperty("viewToggle", true);
        btn->setProperty("fullText", text);
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setIconSize(QSize(14, 14));
        btn->setFixedHeight(28);
        btn->setToolTip(QStringLiteral("%1 — %2").arg(text, tip));
        setThemedIcon(btn, icon);
        layout->addWidget(btn);
        return btn;
    };
    toggleGrid_ = makeToggle(QStringLiteral("Grid"), QStringLiteral("pascalToggleGrid"), QStringLiteral("grid"), QStringLiteral("Show grid"));
    toggleCutaway_ = makeToggle(QStringLiteral("Cutaway"), QStringLiteral("pascalToggleCutaway"), QStringLiteral("cube"), QStringLiteral("Cut walls at 1.25 m to inspect the interior"));
    toggleXray_ = makeToggle(QStringLiteral("X-Ray"), QStringLiteral("pascalToggleXray"), QStringLiteral("layers"), QStringLiteral("Make elements translucent"));
    toggleExploded_ = makeToggle(QStringLiteral("Exploded"), QStringLiteral("pascalToggleExploded"), QStringLiteral("layers"), QStringLiteral("Explode levels apart"));
    toggleRoof_ = makeToggle(QStringLiteral("Roof"), QStringLiteral("pascalToggleRoof"), QStringLiteral("roof"), QStringLiteral("Show roofs"));
    toggleLabels_ = makeToggle(QStringLiteral("Labels"), QStringLiteral("pascalToggleLabels"), QStringLiteral("room"), QStringLiteral("Show room labels in plan, cutaway or with roof off"));
    toggleDims_ = makeToggle(QStringLiteral("Dims"), QStringLiteral("pascalToggleDims"), QStringLiteral("measure"), QStringLiteral("Show dimensions"));

    auto applyEnv = [this](const std::function<void(PascalEnvironment&)>& fn) {
        if (updatingUi_ || !doc_) return;
        PascalEnvironment env = doc_->environment();
        fn(env);
        doc_->setEnvironment(env, false);
        if (viewport_) viewport_->setGridVisible(env.showGrid);
        updateViewBarToggles();
        updateEnvironmentControls();
        if (viewport_) viewport_->update();
    };
    connect(toggleGrid_, &QPushButton::toggled, this, [applyEnv](bool on) { applyEnv([on](PascalEnvironment& e) { e.showGrid = on; }); });
    connect(toggleCutaway_, &QPushButton::toggled, this, [applyEnv](bool on) { applyEnv([on](PascalEnvironment& e) { e.cutaway = on; }); });
    connect(toggleXray_, &QPushButton::toggled, this, [applyEnv](bool on) { applyEnv([on](PascalEnvironment& e) { e.xray = on; }); });
    connect(toggleExploded_, &QPushButton::toggled, this, [applyEnv](bool on) { applyEnv([on](PascalEnvironment& e) { e.exploded = on; }); });
    connect(toggleRoof_, &QPushButton::toggled, this, [applyEnv](bool on) { applyEnv([on](PascalEnvironment& e) { e.showRoof = on; }); });
    connect(toggleLabels_, &QPushButton::toggled, this, [applyEnv](bool on) { applyEnv([on](PascalEnvironment& e) { e.showRoomLabels = on; }); });
    connect(toggleDims_, &QPushButton::toggled, this, [applyEnv](bool on) { applyEnv([on](PascalEnvironment& e) { e.showDimensions = on; }); });

    layout->addStretch(1);

    auto makeViewButton = [&](const QString& objectName, const QString& icon, const QString& tip, const std::function<void()>& fn) {
        auto* btn = new QToolButton(bar);
        btn->setObjectName(objectName);
        btn->setProperty("viewBarButton", true);
        btn->setToolTip(tip);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setIconSize(QSize(16, 16));
        btn->setFixedSize(28, 28);
        setThemedIcon(btn, icon);
        connect(btn, &QToolButton::clicked, this, [fn]() { fn(); });
        layout->addWidget(btn);
        return btn;
    };
    makeViewButton(QStringLiteral("pascalZoomOutButton"), QStringLiteral("zoom-out"), QStringLiteral("Zoom out"), [this]() { if (viewport_) viewport_->zoomOut(); });
    makeViewButton(QStringLiteral("pascalZoomInButton"), QStringLiteral("zoom-in"), QStringLiteral("Zoom in"), [this]() { if (viewport_) viewport_->zoomIn(); });
    fitButton_ = makeViewButton(QStringLiteral("pascalFitButton"), QStringLiteral("fit"), QStringLiteral("Fit view to scene (F)"), [this]() { fitView(); });
    return bar;
}

QWidget* PascalPage::buildStatusBar()
{
    auto* bar = new QFrame(this);
    bar->setObjectName(QStringLiteral("pascalStatusBar"));
    bar->setFixedHeight(28);
    auto* layout = new QHBoxLayout(bar);
    layout->setContentsMargins(12, 0, 12, 0);
    layout->setSpacing(12);
    coordsLabel_ = new QLabel(QStringLiteral("X 0.00  ·  Z 0.00"), bar);
    coordsLabel_->setObjectName(QStringLiteral("pascalCoords"));
    coordsLabel_->setMinimumWidth(140);
    hintLabel_ = new QLabel(bar);
    hintLabel_->setObjectName(QStringLiteral("pascalHint"));
    hintLabel_->setText(viewport_ ? viewport_->hintText() : QString());
    viewStatsLabel_ = new QLabel(bar);
    viewStatsLabel_->setObjectName(QStringLiteral("pascalViewStats"));
    measureLabel_ = new QLabel(bar);
    measureLabel_->setObjectName(QStringLiteral("pascalMeasure"));
    layout->addWidget(coordsLabel_);
    layout->addWidget(viewStatsLabel_);
    layout->addWidget(hintLabel_, 1);
    layout->addWidget(measureLabel_);
    return bar;
}

QWidget* PascalPage::buildRightPanel()
{
    auto* panel = new QFrame(this);
    panel->setObjectName(QStringLiteral("pascalRightPanel"));
    panel->setFixedWidth(326);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    rightTabs_ = new QTabWidget(panel);
    rightTabs_->setObjectName(QStringLiteral("pascalRightTabs"));
    rightTabs_->setDocumentMode(true);
    rightTabs_->addTab(buildInspectorTab(), QStringLiteral("Inspect"));
    rightTabs_->addTab(buildSceneTab(), QStringLiteral("Scene"));
    rightTabs_->addTab(buildEnvironmentTab(), QStringLiteral("Env"));
    rightTabs_->addTab(buildMapTab(), QStringLiteral("Map"));
    rightTabs_->addTab(buildPlanTab(), QStringLiteral("Plan"));
    layout->addWidget(rightTabs_);
    return panel;
}

QWidget* PascalPage::buildInspectorTab()
{
    auto* scroll = new QScrollArea();
    scroll->setObjectName(QStringLiteral("pascalInspectorScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("pascalInspectorContent"));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    inspectorEmptyLabel_ = new QLabel(QStringLiteral("Select an element in the viewport or the Scene tree to inspect its size, position, material and visibility."), content);
    inspectorEmptyLabel_->setObjectName(QStringLiteral("pascalInspectorEmpty"));
    inspectorEmptyLabel_->setWordWrap(true);
    layout->addWidget(inspectorEmptyLabel_);

    inspectorForm_ = new QWidget(content);
    inspectorForm_->setObjectName(QStringLiteral("pascalInspectorForm"));
    auto* formLayout = new QVBoxLayout(inspectorForm_);
    formLayout->setContentsMargins(0, 0, 0, 0);
    formLayout->setSpacing(9);

    auto* nameLabel = new QLabel(QStringLiteral("Name"), inspectorForm_);
    nameLabel->setObjectName(QStringLiteral("pascalFieldLabel"));
    formLayout->addWidget(nameLabel);
    inspName_ = new QLineEdit(inspectorForm_);
    inspName_->setObjectName(QStringLiteral("pascalInspectorName"));
    formLayout->addWidget(inspName_);

    inspTypeLabel_ = new QLabel(inspectorForm_);
    inspTypeLabel_->setObjectName(QStringLiteral("pascalInspectorType"));
    inspSubTypeLabel_ = new QLabel(inspectorForm_);
    inspSubTypeLabel_->setObjectName(QStringLiteral("pascalInspectorSubType"));
    inspSubTypeLabel_->setWordWrap(true);
    formLayout->addWidget(inspTypeLabel_);
    formLayout->addWidget(inspSubTypeLabel_);

    auto* divider = new QFrame(inspectorForm_);
    divider->setObjectName(QStringLiteral("pascalDivider"));
    divider->setFixedHeight(1);
    formLayout->addWidget(divider);

    auto* form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(7);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    auto makeSpin = [&](const QString& objectName, double min, double max, double step, int decimals, const QString& suffix, QWidget* parent) {
        auto* spin = new QDoubleSpinBox(parent);
        spin->setObjectName(objectName);
        spin->setRange(min, max);
        spin->setSingleStep(step);
        spin->setDecimals(decimals);
        if (!suffix.isEmpty()) spin->setSuffix(suffix);
        spin->setKeyboardTracking(false);
        spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
        spin->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        spin->setMinimumHeight(30);
        return spin;
    };
    auto makeLabel = [&](const QString& text) {
        auto* label = new QLabel(text, inspectorForm_);
        label->setObjectName(QStringLiteral("pascalFormLabel"));
        return label;
    };

    inspLevel_ = new QComboBox(inspectorForm_);
    inspLevel_->setObjectName(QStringLiteral("pascalInspectorLevel"));
    form->addRow(makeLabel(QStringLiteral("Level")), inspLevel_);

    inspMaterial_ = new QComboBox(inspectorForm_);
    inspMaterial_->setObjectName(QStringLiteral("pascalInspectorMaterial"));
    for (const PascalMaterial& mat : pascalMaterials())
        inspMaterial_->addItem(colorSwatchIcon(mat.color, 14), mat.name, mat.id);
    form->addRow(makeLabel(QStringLiteral("Material")), inspMaterial_);

    inspX_ = makeSpin(QStringLiteral("pascalInspectorX"), -500.0, 500.0, 0.25, 2, QStringLiteral(" m"), inspectorForm_);
    inspZ_ = makeSpin(QStringLiteral("pascalInspectorZ"), -500.0, 500.0, 0.25, 2, QStringLiteral(" m"), inspectorForm_);
    auto* posRow = new QHBoxLayout();
    posRow->setSpacing(6);
    posRow->addWidget(inspX_);
    posRow->addWidget(inspZ_);
    form->addRow(makeLabel(QStringLiteral("Position X / Z")), posRow);

    inspY_ = makeSpin(QStringLiteral("pascalInspectorY"), -10.0, 30.0, 0.1, 2, QStringLiteral(" m"), inspectorForm_);
    inspRotation_ = makeSpin(QStringLiteral("pascalInspectorRotation"), -360.0, 360.0, 15.0, 1, QStringLiteral("°"), inspectorForm_);
    auto* rotRow = new QHBoxLayout();
    rotRow->setSpacing(6);
    rotRow->addWidget(inspY_);
    rotRow->addWidget(inspRotation_);
    form->addRow(makeLabel(QStringLiteral("Base Y / Rotation")), rotRow);

    inspWidth_ = makeSpin(QStringLiteral("pascalInspectorWidth"), 0.05, 200.0, 0.1, 2, QStringLiteral(" m"), inspectorForm_);
    inspDepth_ = makeSpin(QStringLiteral("pascalInspectorDepth"), 0.05, 200.0, 0.1, 2, QStringLiteral(" m"), inspectorForm_);
    auto* wdRow = new QHBoxLayout();
    wdRow->setSpacing(6);
    wdRow->addWidget(inspWidth_);
    wdRow->addWidget(inspDepth_);
    form->addRow(makeLabel(QStringLiteral("Width / Depth")), wdRow);

    inspHeight_ = makeSpin(QStringLiteral("pascalInspectorHeight"), 0.01, 100.0, 0.1, 2, QStringLiteral(" m"), inspectorForm_);
    inspThickness_ = makeSpin(QStringLiteral("pascalInspectorThickness"), 0.01, 5.0, 0.02, 2, QStringLiteral(" m"), inspectorForm_);
    auto* htRow = new QHBoxLayout();
    htRow->setSpacing(6);
    htRow->addWidget(inspHeight_);
    htRow->addWidget(inspThickness_);
    form->addRow(makeLabel(QStringLiteral("Height / Thickness")), htRow);

    inspSill_ = makeSpin(QStringLiteral("pascalInspectorSill"), 0.0, 10.0, 0.05, 2, QStringLiteral(" m"), inspectorForm_);
    form->addRow(makeLabel(QStringLiteral("Sill height")), inspSill_);

    auto* checksRow = new QHBoxLayout();
    checksRow->setSpacing(14);
    inspVisible_ = new QCheckBox(QStringLiteral("Visible"), inspectorForm_);
    inspVisible_->setObjectName(QStringLiteral("pascalInspectorVisible"));
    inspLocked_ = new QCheckBox(QStringLiteral("Locked"), inspectorForm_);
    inspLocked_->setObjectName(QStringLiteral("pascalInspectorLocked"));
    checksRow->addWidget(inspVisible_);
    checksRow->addWidget(inspLocked_);
    checksRow->addStretch(1);
    form->addRow(makeLabel(QStringLiteral("State")), checksRow);

    formLayout->addLayout(form);

    inspInfoLabel_ = new QLabel(inspectorForm_);
    inspInfoLabel_->setObjectName(QStringLiteral("pascalInspectorInfo"));
    inspInfoLabel_->setWordWrap(true);
    formLayout->addWidget(inspInfoLabel_);

    auto* buttonsRow = new QHBoxLayout();
    buttonsRow->setSpacing(7);
    duplicateButton_ = new QPushButton(QStringLiteral("Duplicate"), inspectorForm_);
    duplicateButton_->setObjectName(QStringLiteral("pascalDuplicateButton"));
    duplicateButton_->setProperty("toolButton", true);
    duplicateButton_->setCursor(Qt::PointingHandCursor);
    setThemedIcon(duplicateButton_, QStringLiteral("layers"));
    connect(duplicateButton_, &QPushButton::clicked, this, &PascalPage::onDuplicateSelected);
    deleteButton_ = new QPushButton(QStringLiteral("Delete"), inspectorForm_);
    deleteButton_->setObjectName(QStringLiteral("pascalDeleteButton"));
    deleteButton_->setProperty("toolButton", true);
    deleteButton_->setProperty("danger", true);
    deleteButton_->setCursor(Qt::PointingHandCursor);
    setThemedIcon(deleteButton_, QStringLiteral("delete"), QStringLiteral("danger"));
    connect(deleteButton_, &QPushButton::clicked, this, &PascalPage::onDeleteSelected);
    buttonsRow->addWidget(duplicateButton_);
    buttonsRow->addWidget(deleteButton_);
    formLayout->addLayout(buttonsRow);
    formLayout->addStretch(1);

    layout->addWidget(inspectorForm_, 1);
    layout->addStretch(1);
    scroll->setWidget(content);
    setInspectorEnabled(false);
    return scroll;
}

QWidget* PascalPage::buildSceneTab()
{
    auto* w = new QWidget();
    w->setObjectName(QStringLiteral("pascalSceneTab"));
    auto* layout = new QVBoxLayout(w);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(9);
    sceneStatsLabel_ = new QLabel(w);
    sceneStatsLabel_->setObjectName(QStringLiteral("pascalSceneStats"));
    sceneStatsLabel_->setWordWrap(true);
    layout->addWidget(sceneStatsLabel_);
    sceneTree_ = new QTreeWidget(w);
    sceneTree_->setObjectName(QStringLiteral("pascalSceneTree"));
    sceneTree_->setColumnCount(2);
    sceneTree_->setHeaderLabels({QStringLiteral("Element"), QStringLiteral("Info")});
    sceneTree_->setSelectionMode(QAbstractItemView::SingleSelection);
    sceneTree_->setRootIsDecorated(true);
    sceneTree_->setIndentation(14);
    sceneTree_->setAlternatingRowColors(false);
    sceneTree_->header()->setStretchLastSection(true);
    sceneTree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    sceneTree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    connect(sceneTree_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem*, int) { onSceneTreeClicked(); });
    layout->addWidget(sceneTree_, 1);

    auto* row = new QHBoxLayout();
    row->setSpacing(7);
    auto* dup = new QPushButton(QStringLiteral("Duplicate"), w);
    dup->setObjectName(QStringLiteral("pascalTreeDuplicate"));
    dup->setProperty("toolButton", true);
    setThemedIcon(dup, QStringLiteral("layers"));
    connect(dup, &QPushButton::clicked, this, &PascalPage::onDuplicateSelected);
    auto* del = new QPushButton(QStringLiteral("Delete"), w);
    del->setObjectName(QStringLiteral("pascalTreeDelete"));
    del->setProperty("toolButton", true);
    del->setProperty("danger", true);
    setThemedIcon(del, QStringLiteral("delete"), QStringLiteral("danger"));
    connect(del, &QPushButton::clicked, this, &PascalPage::onDeleteSelected);
    row->addWidget(dup);
    row->addWidget(del);
    layout->addLayout(row);
    return w;
}

QWidget* PascalPage::buildEnvironmentTab()
{
    auto* scroll = new QScrollArea();
    scroll->setObjectName(QStringLiteral("pascalEnvScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("pascalEnvContent"));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(9);

    auto* sunTitle = new QLabel(QStringLiteral("Sun & sky"), content);
    sunTitle->setObjectName(QStringLiteral("pascalCardTitle"));
    layout->addWidget(sunTitle);

    auto makeSliderRow = [&](const QString& label, const QString& objectName, int min, int max, QSlider** sliderOut, QLabel** valueOut) {
        auto* row = new QHBoxLayout();
        row->setSpacing(8);
        auto* lbl = new QLabel(label, content);
        lbl->setObjectName(QStringLiteral("pascalFormLabel"));
        lbl->setMinimumWidth(72);
        auto* slider = new QSlider(Qt::Horizontal, content);
        slider->setObjectName(objectName);
        slider->setRange(min, max);
        auto* value = new QLabel(content);
        value->setObjectName(QStringLiteral("pascalSliderValue"));
        value->setMinimumWidth(42);
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        row->addWidget(lbl);
        row->addWidget(slider, 1);
        row->addWidget(value);
        layout->addLayout(row);
        *sliderOut = slider;
        *valueOut = value;
    };
    makeSliderRow(QStringLiteral("Sun time"), QStringLiteral("pascalEnvSunTime"), 60, 200, &envSunTime_, &envSunTimeValue_);
    makeSliderRow(QStringLiteral("Azimuth"), QStringLiteral("pascalEnvSunAzimuth"), 0, 360, &envSunAzimuth_, &envSunAzimuthValue_);
    makeSliderRow(QStringLiteral("Altitude"), QStringLiteral("pascalEnvSunAltitude"), 8, 88, &envSunAltitude_, &envSunAltitudeValue_);
    makeSliderRow(QStringLiteral("Exposure"), QStringLiteral("pascalEnvExposure"), 50, 150, &envExposure_, &envExposureValue_);
    makeSliderRow(QStringLiteral("Ambient"), QStringLiteral("pascalEnvAmbient"), 10, 80, &envAmbient_, &envAmbientValue_);

    auto* skyRow = new QHBoxLayout();
    auto* skyLabel = new QLabel(QStringLiteral("Sky preset"), content);
    skyLabel->setObjectName(QStringLiteral("pascalFormLabel"));
    envSkyPreset_ = new QComboBox(content);
    envSkyPreset_->setObjectName(QStringLiteral("pascalEnvSky"));
    envSkyPreset_->addItem(QStringLiteral("Day"), QStringLiteral("day"));
    envSkyPreset_->addItem(QStringLiteral("Golden hour"), QStringLiteral("golden"));
    envSkyPreset_->addItem(QStringLiteral("Overcast"), QStringLiteral("overcast"));
    envSkyPreset_->addItem(QStringLiteral("Dusk"), QStringLiteral("dusk"));
    envSkyPreset_->addItem(QStringLiteral("Night"), QStringLiteral("night"));
    skyRow->addWidget(skyLabel);
    skyRow->addWidget(envSkyPreset_, 1);
    layout->addLayout(skyRow);

    auto* groundRow = new QHBoxLayout();
    auto* groundLabel = new QLabel(QStringLiteral("Ground"), content);
    groundLabel->setObjectName(QStringLiteral("pascalFormLabel"));
    envGroundMaterial_ = new QComboBox(content);
    envGroundMaterial_->setObjectName(QStringLiteral("pascalEnvGround"));
    envGroundMaterial_->addItem(QStringLiteral("Grass"), QStringLiteral("grass"));
    envGroundMaterial_->addItem(QStringLiteral("Concrete"), QStringLiteral("concrete"));
    envGroundMaterial_->addItem(QStringLiteral("Asphalt"), QStringLiteral("asphalt"));
    envGroundMaterial_->addItem(QStringLiteral("Wood deck"), QStringLiteral("oak_wood"));
    groundRow->addWidget(groundLabel);
    groundRow->addWidget(envGroundMaterial_, 1);
    layout->addLayout(groundRow);

    auto* divider = new QFrame(content);
    divider->setObjectName(QStringLiteral("pascalDivider"));
    divider->setFixedHeight(1);
    layout->addWidget(divider);

    auto* viewTitle = new QLabel(QStringLiteral("Viewport aids"), content);
    viewTitle->setObjectName(QStringLiteral("pascalCardTitle"));
    layout->addWidget(viewTitle);
    envShowGrid_ = new QCheckBox(QStringLiteral("Show grid"), content);
    envShowGrid_->setObjectName(QStringLiteral("pascalEnvShowGrid"));
    envSnap_ = new QCheckBox(QStringLiteral("Snap to grid"), content);
    envSnap_->setObjectName(QStringLiteral("pascalEnvSnap"));
    envShowWallsBelow_ = new QCheckBox(QStringLiteral("Show walls below active level"), content);
    envShowWallsBelow_->setObjectName(QStringLiteral("pascalEnvWallsBelow"));
    layout->addWidget(envShowGrid_);
    layout->addWidget(envSnap_);
    layout->addWidget(envShowWallsBelow_);

    auto* snapRow = new QHBoxLayout();
    auto* snapLabel = new QLabel(QStringLiteral("Snap size"), content);
    snapLabel->setObjectName(QStringLiteral("pascalFormLabel"));
    envSnapSize_ = new QDoubleSpinBox(content);
    envSnapSize_->setObjectName(QStringLiteral("pascalEnvSnapSize"));
    envSnapSize_->setRange(0.05, 2.0);
    envSnapSize_->setSingleStep(0.05);
    envSnapSize_->setDecimals(2);
    envSnapSize_->setSuffix(QStringLiteral(" m"));
    snapRow->addWidget(snapLabel);
    snapRow->addWidget(envSnapSize_, 1);
    layout->addLayout(snapRow);
    layout->addStretch(1);
    scroll->setWidget(content);
    return scroll;
}

QWidget* PascalPage::buildMapTab()
{
    auto* w = new QWidget();
    w->setObjectName(QStringLiteral("pascalMapTab"));
    auto* layout = new QVBoxLayout(w);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("Location"), w);
    title->setObjectName(QStringLiteral("pascalPanelTitle"));
    layout->addWidget(title);
    auto* subtitle = makeSectionSubtitle(QStringLiteral("Choose where your building sits. Search an address or click the map — LazyCoder Studio uses the OpenStreetMap / OpenMap API for tiles and place search."), w);
    layout->addWidget(subtitle);

    openMap_ = new OpenMapClient(this);
    if (viewport_) viewport_->setOpenMapClient(openMap_);

    auto* searchRow = new QHBoxLayout();
    searchRow->setSpacing(6);
    mapSearchEdit_ = new QLineEdit(w);
    mapSearchEdit_->setObjectName(QStringLiteral("pascalMapSearch"));
    mapSearchEdit_->setPlaceholderText(QStringLiteral("Search place, address or landmark…"));
    mapSearchEdit_->setClearButtonEnabled(true);
    connect(mapSearchEdit_, &QLineEdit::returnPressed, this, &PascalPage::onMapSearch);
    mapSearchButton_ = new QPushButton(QStringLiteral("Search"), w);
    mapSearchButton_->setObjectName(QStringLiteral("pascalMapSearchButton"));
    mapSearchButton_->setCursor(Qt::PointingHandCursor);
    setThemedIcon(mapSearchButton_, QStringLiteral("search"));
    connect(mapSearchButton_, &QPushButton::clicked, this, &PascalPage::onMapSearch);
    searchRow->addWidget(mapSearchEdit_, 1);
    searchRow->addWidget(mapSearchButton_);
    layout->addLayout(searchRow);

    mapResultsList_ = new QListWidget(w);
    mapResultsList_->setObjectName(QStringLiteral("pascalMapResults"));
    mapResultsList_->setMaximumHeight(108);
    mapResultsList_->setVisible(false);
    mapResultsList_->setSelectionMode(QAbstractItemView::SingleSelection);
    connect(mapResultsList_, &QListWidget::itemClicked, this, [this](QListWidgetItem*) { onMapResultSelected(); });
    connect(mapResultsList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (updatingUi_ || row < 0) return;
        onMapResultSelected();
    });
    layout->addWidget(mapResultsList_);

    mapWidget_ = new PascalMapWidget(openMap_, w);
    mapWidget_->setObjectName(QStringLiteral("pascalMapWidget"));
    mapWidget_->setMinimumHeight(210);
    mapWidget_->setAccentColor(studioAccent());
    mapWidget_->setDarkTheme(studioTheme().dark);
    layout->addWidget(mapWidget_, 1);

    connect(mapWidget_, &PascalMapWidget::locationClicked, this, &PascalPage::onMapClicked);
    connect(mapWidget_, &PascalMapWidget::statusMessage, this, [this](const QString& message) {
        if (mapStatusLabel_) mapStatusLabel_->setText(message);
        setStatus(message);
    });

    mapCoordsLabel_ = new QLabel(QStringLiteral("No location selected — search for a place or click the map."), w);
    mapCoordsLabel_->setObjectName(QStringLiteral("pascalMapCoords"));
    mapCoordsLabel_->setWordWrap(true);
    layout->addWidget(mapCoordsLabel_);

    mapStatusLabel_ = new QLabel(QStringLiteral("Search for a place or click the map to choose where your building sits."), w);
    mapStatusLabel_->setObjectName(QStringLiteral("pascalMapStatus"));
    mapStatusLabel_->setWordWrap(true);
    layout->addWidget(mapStatusLabel_);

    auto* providerLabel = new QLabel(QStringLiteral("Map tiles & geocoding: OpenStreetMap / Nominatim (OpenMap API)."), w);
    providerLabel->setObjectName(QStringLiteral("pascalMapProvider"));
    providerLabel->setWordWrap(true);
    layout->addWidget(providerLabel);

    auto* buttonRow = new QHBoxLayout();
    buttonRow->setSpacing(7);
    mapApplyButton_ = new QPushButton(QStringLiteral("Visualize building here"), w);
    mapApplyButton_->setObjectName(QStringLiteral("pascalMapApplyButton"));
    mapApplyButton_->setProperty("primaryButton", true);
    mapApplyButton_->setCursor(Qt::PointingHandCursor);
    mapApplyButton_->setEnabled(false);
    setThemedIcon(mapApplyButton_, QStringLiteral("site"), QStringLiteral("onAccent"));
    connect(mapApplyButton_, &QPushButton::clicked, this, &PascalPage::onMapApplyLocation);
    mapClearButton_ = new QPushButton(QStringLiteral("Clear"), w);
    mapClearButton_->setObjectName(QStringLiteral("pascalMapClearButton"));
    mapClearButton_->setProperty("toolButton", true);
    mapClearButton_->setCursor(Qt::PointingHandCursor);
    mapClearButton_->setEnabled(false);
    connect(mapClearButton_, &QPushButton::clicked, this, &PascalPage::onMapClearLocation);
    buttonRow->addWidget(mapApplyButton_, 1);
    buttonRow->addWidget(mapClearButton_);
    layout->addLayout(buttonRow);

    mapShowContextCheck_ = new QCheckBox(QStringLiteral("Show map as ground in 3D & Floor Plan"), w);
    mapShowContextCheck_->setObjectName(QStringLiteral("pascalMapShowContext"));
    connect(mapShowContextCheck_, &QCheckBox::toggled, this, &PascalPage::onMapContextToggled);
    layout->addWidget(mapShowContextCheck_);

    connect(openMap_, &OpenMapClient::searchFinished, this, [this](const QVector<OpenMapPlace>& places) {
        if (mapSearchButton_) mapSearchButton_->setEnabled(true);
        mapSearchResults_ = places;
        const bool previous = updatingUi_;
        updatingUi_ = true;
        if (mapResultsList_) {
            mapResultsList_->clear();
            for (int i = 0; i < places.size(); ++i) {
                const OpenMapPlace& place = places.at(i);
                auto* item = new QListWidgetItem(QStringLiteral("%1\n%2").arg(place.name, place.displayName));
                item->setData(Qt::UserRole, i);
                item->setToolTip(place.displayName);
                mapResultsList_->addItem(item);
            }
            mapResultsList_->setVisible(!places.isEmpty());
            if (!places.isEmpty()) mapResultsList_->setCurrentRow(0);
        }
        updatingUi_ = previous;
        if (!places.isEmpty()) {
            const OpenMapPlace& place = places.first();
            pendingLocation_ = PascalGeoLocation();
            pendingLocation_.valid = true;
            pendingLocation_.name = place.name;
            pendingLocation_.displayName = place.displayName;
            pendingLocation_.provider = openMap_ ? openMap_->providerLabel() : QStringLiteral("OpenStreetMap");
            pendingLocation_.latitude = place.latitude;
            pendingLocation_.longitude = place.longitude;
            pendingLocation_.zoom = 18;
            hasPendingLocation_ = true;
            if (mapWidget_) {
                mapWidget_->setCenter(place.latitude, place.longitude, 18);
                mapWidget_->setSelected(place.latitude, place.longitude, true, place.name);
            }
            updateMapPanel();
            if (mapStatusLabel_) {
                mapStatusLabel_->setText(places.size() == 1
                    ? QStringLiteral("Found %1 on OpenStreetMap — press Visualize building here.").arg(place.name)
                    : QStringLiteral("Found %1 places on OpenStreetMap — choose one, then press Visualize building here.").arg(places.size()));
            }
            setStatus(QStringLiteral("Location selected: %1").arg(place.name));
        } else {
            if (mapStatusLabel_) mapStatusLabel_->setText(QStringLiteral("No places matched your search."));
        }
    });
    connect(openMap_, &OpenMapClient::searchFailed, this, [this](const QString& error) {
        if (mapSearchButton_) mapSearchButton_->setEnabled(true);
        if (mapStatusLabel_) mapStatusLabel_->setText(error);
        setStatus(error);
    });
    connect(openMap_, &OpenMapClient::reverseFinished, this, [this](const OpenMapPlace& place) {
        if (!hasPendingLocation_ || !pendingLocation_.valid) return;
        if (std::abs(pendingLocation_.latitude - place.latitude) > 0.05
            || std::abs(pendingLocation_.longitude - place.longitude) > 0.05) return;
        pendingLocation_.name = place.name;
        pendingLocation_.displayName = place.displayName;
        if (mapWidget_) mapWidget_->setSelected(pendingLocation_.latitude, pendingLocation_.longitude, true, pendingLocation_.name);
        updateMapPanel();
        if (mapStatusLabel_) {
            mapStatusLabel_->setText(QStringLiteral("Selected %1 — press Visualize building here.").arg(place.name));
        }
    });
    connect(openMap_, &OpenMapClient::reverseFailed, this, [this](const QString&) {
        if (!hasPendingLocation_ || !pendingLocation_.valid) return;
        if (pendingLocation_.name.isEmpty()) {
            pendingLocation_.name = OpenMapClient::formatCoordinates(pendingLocation_.latitude, pendingLocation_.longitude);
            if (mapWidget_) mapWidget_->setSelected(pendingLocation_.latitude, pendingLocation_.longitude, true, pendingLocation_.name);
        }
        updateMapPanel();
        if (mapStatusLabel_) {
            mapStatusLabel_->setText(QStringLiteral("Selected %1 — place name lookup unavailable, coordinates will be used.").arg(pendingLocation_.name));
        }
    });

    updateMapPanel();
    return w;
}

QWidget* PascalPage::buildPlanTab()
{
    auto* w = new QWidget();
    w->setObjectName(QStringLiteral("pascalPlanTab"));
    auto* layout = new QVBoxLayout(w);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(9);
    auto* title = new QLabel(QStringLiteral("Plan summary"), w);
    title->setObjectName(QStringLiteral("pascalCardTitle"));
    layout->addWidget(title);
    planSummary_ = new QPlainTextEdit(w);
    planSummary_->setObjectName(QStringLiteral("pascalPlanSummary"));
    planSummary_->setReadOnly(true);
    planSummary_->setMinimumHeight(150);
    layout->addWidget(planSummary_, 1);

    auto* editLabel = new QLabel(QStringLiteral("Refine with a prompt"), w);
    editLabel->setObjectName(QStringLiteral("pascalFieldLabel"));
    layout->addWidget(editLabel);
    planEdit_ = new QLineEdit(w);
    planEdit_->setObjectName(QStringLiteral("pascalPlanEdit"));
    planEdit_->setPlaceholderText(QStringLiteral("add a bedroom, add a pool, make it bigger…"));
    connect(planEdit_, &QLineEdit::returnPressed, this, &PascalPage::onPlanApply);
    layout->addWidget(planEdit_);
    planApplyButton_ = new QPushButton(QStringLiteral("Apply edit"), w);
    planApplyButton_->setObjectName(QStringLiteral("pascalPlanApply"));
    planApplyButton_->setProperty("toolButton", true);
    planApplyButton_->setCursor(Qt::PointingHandCursor);
    setThemedIcon(planApplyButton_, QStringLiteral("sparkles"), QStringLiteral("accent"));
    connect(planApplyButton_, &QPushButton::clicked, this, &PascalPage::onPlanApply);
    layout->addWidget(planApplyButton_);

    auto* exportLabel = new QLabel(QStringLiteral("Export"), w);
    exportLabel->setObjectName(QStringLiteral("pascalFieldLabel"));
    layout->addWidget(exportLabel);
    auto* row1 = new QHBoxLayout();
    row1->setSpacing(7);
    auto makeExport = [&](const QString& text, const QString& objName, const std::function<void()>& fn) {
        auto* btn = new QPushButton(text, w);
        btn->setObjectName(objName);
        btn->setProperty("toolButton", true);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [fn]() { fn(); });
        return btn;
    };
    row1->addWidget(makeExport(QStringLiteral("Scene JSON"), QStringLiteral("pascalPlanExportJson"), [this]() { onExportJson(); }));
    row1->addWidget(makeExport(QStringLiteral("OBJ model"), QStringLiteral("pascalPlanExportObj"), [this]() { onExportObj(); }));
    layout->addLayout(row1);
    auto* row2 = new QHBoxLayout();
    row2->setSpacing(7);
    row2->addWidget(makeExport(QStringLiteral("Floor plan SVG"), QStringLiteral("pascalPlanExportSvg"), [this]() { onExportSvg(); }));
    row2->addWidget(makeExport(QStringLiteral("Viewport PNG"), QStringLiteral("pascalPlanExportPng"), [this]() { onExportPng(); }));
    layout->addLayout(row2);
    return w;
}

void PascalPage::connectDocument()
{
    connect(doc_, &PascalDocument::changed, this, &PascalPage::onDocumentChanged);
    connect(doc_, &PascalDocument::selectionChanged, this, &PascalPage::onSelectionChanged);
    connect(doc_, &PascalDocument::historyChanged, this, [this]() { updateUndoRedo(); });
}

void PascalPage::connectSignals()
{
    connect(viewport_, &PascalViewport::toolChanged, this, &PascalPage::onToolChanged);
    connect(viewport_, &PascalViewport::viewModeChanged, this, &PascalPage::onViewModeChanged);
    connect(viewport_, &PascalViewport::cameraModeChanged, this, &PascalPage::onCameraModeChanged);
    connect(viewport_, &PascalViewport::markedSpotChanged, this, &PascalPage::onMarkedSpotChanged);
    connect(viewport_, &PascalViewport::statusMessage, this, &PascalPage::onStatusMessage);
    connect(viewport_, &PascalViewport::cursorMoved, this, &PascalPage::onCursorMoved);
    connect(viewport_, &PascalViewport::measurementChanged, this, [this](const QString& text) {
        if (measureLabel_) measureLabel_->setText(text);
    });

    connect(inspName_, &QLineEdit::editingFinished, this, &PascalPage::onInspectorEdited);
    for (QDoubleSpinBox* spin : {inspX_, inspY_, inspZ_, inspRotation_, inspWidth_, inspDepth_, inspHeight_, inspThickness_, inspSill_}) {
        connect(spin, &QDoubleSpinBox::valueChanged, this, [this](double) { onInspectorEdited(); });
    }
    connect(inspLevel_, &QComboBox::currentIndexChanged, this, [this](int) { onInspectorEdited(); });
    connect(inspMaterial_, &QComboBox::currentIndexChanged, this, [this](int) { onInspectorEdited(); });
    connect(inspVisible_, &QCheckBox::toggled, this, [this](bool) { onInspectorEdited(); });
    connect(inspLocked_, &QCheckBox::toggled, this, [this](bool) { onInspectorEdited(); });

    for (QSlider* slider : {envSunTime_, envSunAzimuth_, envSunAltitude_, envExposure_, envAmbient_}) {
        connect(slider, &QSlider::valueChanged, this, [this](int) { onEnvironmentEdited(); });
    }
    connect(envSkyPreset_, &QComboBox::currentIndexChanged, this, [this](int) { onEnvironmentEdited(); });
    connect(envGroundMaterial_, &QComboBox::currentIndexChanged, this, [this](int) { onEnvironmentEdited(); });
    connect(envShowGrid_, &QCheckBox::toggled, this, [this](bool) { onEnvironmentEdited(); });
    connect(envSnap_, &QCheckBox::toggled, this, [this](bool) { onEnvironmentEdited(); });
    connect(envShowWallsBelow_, &QCheckBox::toggled, this, [this](bool) { onEnvironmentEdited(); });
    connect(envSnapSize_, &QDoubleSpinBox::valueChanged, this, [this](double) { onEnvironmentEdited(); });

    connect(levelList_, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        if (updatingUi_ || !item || !doc_) return;
        const int row = levelList_->row(item);
        if (row < 0 || row >= doc_->levels().size()) return;
        const bool visible = item->checkState() == Qt::Checked;
        doc_->setLevelVisible(row, visible);
        setStatus(QStringLiteral("%1 %2").arg(doc_->levels().at(row).name, visible ? QStringLiteral("visible") : QStringLiteral("hidden")));
    });
}

void PascalPage::applyTheme()
{
    const Theme& t = studioTheme();
    const QColor accent = studioAccent();
    const QColor accentFg = studioAccentFg();
    const QColor accentHover = t.violetHover.isValid() ? t.violetHover : accent.lighter(112);
    const QColor accentSoft = t.violetSoft.isValid() ? t.violetSoft : t.alpha(accent, 0.18);
    const QColor danger = t.danger.isValid() ? t.danger : QColor(QStringLiteral("#ef4a4a"));
    const QColor dangerSoft = t.dangerSoft.isValid() ? t.dangerSoft : t.alpha(danger, 0.16);
    auto col = [](const QColor& c, const QString& fallback) { return c.isValid() ? cssColor(c) : fallback; };
    const QString bgLayout = col(t.bgLayout, QStringLiteral("#0f1012"));
    const QString bgContainer = col(t.bgContainer, QStringLiteral("#15161a"));
    const QString bgBase = col(t.bgBase, QStringLiteral("#17181c"));
    const QString bgElevated = col(t.bgElevated, QStringLiteral("#1d1f24"));
    const QString bgInset = col(t.bgInset, QStringLiteral("#111216"));
    const QString bgHover = col(t.bgHover, QStringLiteral("#23252c"));
    const QString bgActive = col(t.bgActive, QStringLiteral("#2b2e36"));
    const QString border = col(t.border, QStringLiteral("#2a2c33"));
    const QString borderSecondary = col(t.borderSecondary, QStringLiteral("#33363f"));
    const QString borderStrong = col(t.borderStrong, QStringLiteral("#464a56"));
    const QString text = col(t.textPrimary, QStringLiteral("#f4f4f5"));
    const QString textSecondary = col(t.textSecondary, QStringLiteral("#b4b6bf"));
    const QString textMuted = col(t.textMuted, QStringLiteral("#858894"));
    const QString accentCss = cssColor(accent);
    const QString accentHoverCss = cssColor(accentHover);
    const QString accentSoftCss = cssColor(accentSoft);
    const QString accentFgCss = cssColor(accentFg);
    const QString dangerCss = cssColor(danger);
    const QString dangerSoftCss = cssColor(dangerSoft);

    QString qss = QStringLiteral(R"QSS(
QWidget#pascalPage { background: @bgLayout; color: @text; }
QFrame#pascalTopBar { background: @bgContainer; border-bottom: 1px solid @border; }
QFrame#pascalRail { background: @bgBase; border-right: 1px solid @border; }
QFrame#pascalLeftPanel { background: @bgBase; border-right: 1px solid @border; }
QFrame#pascalRightPanel { background: @bgBase; border-left: 1px solid @border; }
QWidget#pascalCenter { background: @bgLayout; }
QFrame#pascalViewBar { background: @bgContainer; border-bottom: 1px solid @border; }
QFrame#pascalStatusBar { background: @bgContainer; border-top: 1px solid @border; }
QFrame#pascalViewportHost { background: @bgLayout; }
QLabel#pascalBrandTitle { font-size: 14px; font-weight: 700; color: @text; }
QLabel#pascalBrandSubtitle { font-size: 10px; color: @textMuted; }
QLabel#pascalLogoBadge { background: @accent; color: @accentFg; border-radius: 8px; font-weight: 800; font-size: 11px; }
QLabel#pascalPanelTitle { font-size: 16px; font-weight: 700; color: @text; }
QLabel#pascalPanelSubtitle { font-size: 11px; color: @textMuted; }
QLabel#pascalFieldLabel { font-size: 11px; font-weight: 600; color: @textSecondary; }
QLabel#pascalFormLabel { font-size: 11px; color: @textSecondary; }
QLabel#pascalCardTitle { font-size: 12px; font-weight: 700; color: @text; }
QLabel#pascalCardBody { font-size: 11px; color: @textSecondary; }
QFrame[card="true"] { background: @bgElevated; border: 1px solid @border; border-radius: 10px; }
QFrame#pascalDivider { background: @border; max-height: 1px; min-height: 1px; }
QFrame#pascalVerticalDivider { background: @borderSecondary; }
QFrame#pascalModeGroup { background: @bgInset; border: 1px solid @border; border-radius: 9px; }
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QPlainTextEdit, QTextEdit { background: @bgInset; color: @text; border: 1px solid @border; border-radius: 7px; padding: 5px 8px; selection-background-color: @accent; selection-color: @accentFg; }
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus { border: 1px solid @accent; }
QLineEdit:disabled, QDoubleSpinBox:disabled, QComboBox:disabled { color: @textMuted; background: @bgBase; }
QLineEdit#pascalProjectName { background: transparent; border: 1px solid transparent; padding: 4px 6px; font-weight: 600; }
QLineEdit#pascalProjectName:hover { background: @bgInset; border-color: @border; }
QLineEdit#pascalProjectName:focus { background: @bgInset; border-color: @accent; }
QComboBox::drop-down { border: none; width: 20px; }
QComboBox QAbstractItemView { background: @bgElevated; color: @text; border: 1px solid @border; selection-background-color: @accentSoft; outline: none; }
QPushButton { background: @bgElevated; color: @text; border: 1px solid @border; border-radius: 8px; padding: 6px 10px; }
QPushButton:hover { background: @bgHover; border-color: @borderStrong; }
QPushButton:pressed { background: @bgActive; }
QPushButton:checked { background: @accentSoft; border-color: @accent; color: @text; }
QPushButton:disabled { color: @textMuted; }
QPushButton[compact="true"] { padding: 5px 8px; }
QPushButton[topBarButton="true"] { background: transparent; border: 1px solid transparent; padding: 5px 8px; }
QPushButton[topBarButton="true"]:hover { background: @bgHover; border-color: @border; }
QToolButton { background: transparent; color: @text; border: 1px solid transparent; border-radius: 8px; padding: 5px 7px; }
QToolButton:hover { background: @bgHover; border-color: @border; }
QToolButton:pressed { background: @bgActive; }
QToolButton:checked { background: @accentSoft; border-color: @accent; }
QToolButton:disabled { color: @textMuted; }
QToolButton[topBarButton="true"] { padding: 5px 8px; }
QToolButton[railButton="true"] { background: transparent; border: 1px solid transparent; border-radius: 10px; color: @textSecondary; font-size: 9px; padding: 4px 2px; }
QToolButton[railButton="true"]:hover { background: @bgHover; color: @text; }
QToolButton[railButton="true"]:checked { background: @accentSoft; border-color: @accent; color: @text; }
QToolButton[viewBarButton="true"] { padding: 0; border-radius: 6px; }
QPushButton[segmentButton="true"] { background: transparent; border: 1px solid transparent; border-radius: 6px; padding: 4px 10px; font-size: 11px; font-weight: 600; color: @textSecondary; }
QPushButton[segmentButton="true"]:hover { color: @text; background: @bgHover; }
QPushButton[segmentButton="true"]:checked { background: @accent; color: @accentFg; border-color: @accent; }
QPushButton[toolButton="true"] { text-align: left; padding: 7px 9px; background: @bgElevated; border: 1px solid @border; border-radius: 8px; font-size: 12px; }
QPushButton[toolButton="true"]:hover { background: @bgHover; border-color: @borderStrong; }
QPushButton[toolButton="true"]:checked { background: @accentSoft; border-color: @accent; }
QPushButton[primaryButton="true"] { background: @accent; color: @accentFg; border: 1px solid @accent; font-weight: 700; padding: 8px 12px; border-radius: 8px; }
QPushButton[primaryButton="true"]:hover { background: @accentHover; border-color: @accentHover; }
QPushButton[danger="true"] { color: @danger; }
QPushButton[danger="true"]:hover { background: @dangerSoft; border-color: @danger; }
QPushButton[viewToggle="true"] { background: transparent; border: 1px solid transparent; border-radius: 6px; padding: 4px 6px; font-size: 10px; color: @textSecondary; }
QPushButton[viewToggle="true"]:hover { background: @bgHover; color: @text; }
QPushButton[viewToggle="true"]:checked { background: @accentSoft; border-color: @accent; color: @text; }
QPushButton[dockButton="true"] { background: transparent; border: 1px solid transparent; border-radius: 8px; padding: 5px 9px; font-size: 11px; color: @textSecondary; }
QPushButton[dockButton="true"]:hover { background: @bgHover; color: @text; }
QPushButton[dockButton="true"]:checked { background: @accent; color: @accentFg; border-color: @accent; }
QFrame#pascalDock[compactDock="true"] QPushButton[dockButton="true"] { padding: 5px 5px; }
QFrame#pascalDock { background: @bgContainer; border: 1px solid @border; border-radius: 12px; }
QFrame#pascalAiMarkCard { background: @bgInset; border: 1px solid @border; border-radius: 10px; }
QLabel#pascalAiMarkLabel { font-size: 11px; font-weight: 700; color: @text; }
QLabel#pascalAiMarkDetail { font-size: 10px; color: @textMuted; }
QPushButton#pascalAiMarkClear { padding: 3px 8px; font-size: 10px; }
QPushButton[swatchButton="true"] { text-align: left; padding: 5px 7px; font-size: 11px; background: @bgElevated; border-radius: 7px; }
QPushButton[swatchButton="true"]:checked { background: @accentSoft; border-color: @accent; }
QPushButton[templateCard="true"] { text-align: left; padding: 9px 10px; font-size: 12px; font-weight: 600; border-radius: 10px; background: @bgElevated; }
QPushButton[templateCard="true"]:hover { background: @bgHover; border-color: @accent; }
QPushButton[chipButton="true"] { text-align: left; padding: 6px 9px; font-size: 11px; color: @textSecondary; background: @bgInset; border-radius: 14px; }
QPushButton[chipButton="true"]:hover { color: @text; border-color: @accent; }
QListWidget, QTreeWidget { background: @bgInset; color: @text; border: 1px solid @border; border-radius: 9px; outline: none; padding: 4px; }
QListWidget::item, QTreeWidget::item { padding: 5px 6px; border-radius: 6px; }
QListWidget::item:hover, QTreeWidget::item:hover { background: @bgHover; }
QListWidget::item:selected, QTreeWidget::item:selected { background: @accentSoft; color: @text; }
QTreeWidget QHeaderView::section { background: @bgInset; color: @textMuted; border: none; border-bottom: 1px solid @border; padding: 4px 6px; font-size: 10px; font-weight: 600; }
QTabWidget::pane { border: none; background: transparent; }
QTabBar::tab { background: transparent; color: @textSecondary; padding: 9px 10px; border-bottom: 2px solid transparent; font-size: 11px; font-weight: 600; }
QTabBar::tab:hover { color: @text; }
QTabBar::tab:selected { color: @text; border-bottom: 2px solid @accent; }
QScrollArea { background: transparent; border: none; }
QScrollArea > QWidget > QWidget { background: transparent; }
QScrollBar:vertical { background: transparent; width: 8px; margin: 2px; }
QScrollBar::handle:vertical { background: @borderStrong; border-radius: 4px; min-height: 24px; }
QScrollBar::handle:vertical:hover { background: @textMuted; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QSlider::groove:horizontal { height: 4px; background: @border; border-radius: 2px; }
QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: @accent; }
QSlider::sub-page:horizontal { background: @accent; border-radius: 2px; }
QCheckBox { color: @textSecondary; spacing: 6px; font-size: 12px; }
QCheckBox::indicator { width: 14px; height: 14px; border-radius: 4px; border: 1px solid @borderStrong; background: @bgInset; }
QCheckBox::indicator:checked { background: @accent; border-color: @accent; }
QLabel#pascalInspectorType { font-size: 13px; font-weight: 700; color: @text; }
QLabel#pascalInspectorSubType, QLabel#pascalInspectorInfo, QLabel#pascalInspectorEmpty, QLabel#pascalItemDetail, QLabel#pascalBuildHint, QLabel#pascalLevelStats, QLabel#pascalSceneStats, QLabel#pascalAiStatus, QLabel#pascalAiOutput { font-size: 11px; color: @textMuted; }
QLabel#pascalAiStatus { color: @textSecondary; font-weight: 600; }
QLabel#pascalPaintCurrent { font-size: 11px; color: @textSecondary; }
QLabel#pascalMapCoords { font-size: 11px; font-weight: 600; color: @text; }
QLabel#pascalMapStatus { font-size: 10px; color: @textSecondary; }
QLabel#pascalMapProvider { font-size: 9px; color: @textMuted; }
QListWidget#pascalMapResults { background: @bgInset; border: 1px solid @border; border-radius: 7px; padding: 3px; }
QListWidget#pascalMapResults::item { padding: 4px 5px; border-radius: 5px; }
QListWidget#pascalMapResults::item:selected { background: @accentSoft; color: @text; }
QLabel#pascalCoords, QLabel#pascalHint, QLabel#pascalMeasure, QLabel#pascalViewStats { font-size: 10px; color: @textMuted; }
QLabel#pascalViewBarLabel { font-size: 10px; font-weight: 600; color: @textMuted; }
QLabel#pascalSliderValue { font-size: 10px; color: @textSecondary; }
QLabel#pascalRailHelp { background: @bgElevated; border: 1px solid @border; border-radius: 13px; color: @textMuted; font-size: 11px; font-weight: 700; }
QToolTip { background: @bgElevated; color: @text; border: 1px solid @border; padding: 4px 6px; }
QMenu { background: @bgElevated; color: @text; border: 1px solid @border; padding: 5px; }
QMenu::item { padding: 6px 18px; border-radius: 5px; }
QMenu::item:selected { background: @accentSoft; }
)QSS");
    qss.replace(QStringLiteral("@bgLayout"), bgLayout)
        .replace(QStringLiteral("@bgContainer"), bgContainer)
        .replace(QStringLiteral("@bgBase"), bgBase)
        .replace(QStringLiteral("@bgElevated"), bgElevated)
        .replace(QStringLiteral("@bgInset"), bgInset)
        .replace(QStringLiteral("@bgHover"), bgHover)
        .replace(QStringLiteral("@bgActive"), bgActive)
        .replace(QStringLiteral("@borderStrong"), borderStrong)
        .replace(QStringLiteral("@borderSecondary"), borderSecondary)
        .replace(QStringLiteral("@border"), border)
        .replace(QStringLiteral("@textSecondary"), textSecondary)
        .replace(QStringLiteral("@textMuted"), textMuted)
        .replace(QStringLiteral("@text"), text)
        .replace(QStringLiteral("@accentHover"), accentHoverCss)
        .replace(QStringLiteral("@accentSoft"), accentSoftCss)
        .replace(QStringLiteral("@accentFg"), accentFgCss)
        .replace(QStringLiteral("@accent"), accentCss)
        .replace(QStringLiteral("@dangerSoft"), dangerSoftCss)
        .replace(QStringLiteral("@danger"), dangerCss);
    setStyleSheet(qss);
    if (viewport_) viewport_->setAccentColor(accent);
    if (mapWidget_) {
        mapWidget_->setAccentColor(accent);
        mapWidget_->setDarkTheme(t.dark);
    }
    refreshThemedIcons();
}

void PascalPage::refreshThemedIcons()
{
    for (QAbstractButton* button : findChildren<QAbstractButton*>()) {
        const QVariant kind = button->property("iconKind");
        if (!kind.isValid()) continue;
        const QString tone = button->property("iconTone").toString();
        button->setIcon(studioIcon(kind.toString(), toneColor(tone.isEmpty() ? QStringLiteral("normal") : tone), 18));
    }
}

void PascalPage::refreshIconsForTheme()
{
    refreshThemedIcons();
}

void PascalPage::onDocumentChanged()
{
    if (updatingUi_) return;
    updateProjectName();
    updateSummary();
    updateLevels();
    updateLevelCombo();
    updateSceneTree();
    updateUndoRedo();
    updateViewBarToggles();
    updateEnvironmentControls();
    updateMapPanel();
    if (!updatingInspector_) updateInspector();
}

void PascalPage::onSelectionChanged()
{
    if (updatingUi_) return;
    updateInspector();
    updateSceneTree();
}

void PascalPage::onToolChanged(const QString& tool)
{
    updateToolButtons();
    if (hintLabel_ && viewport_) hintLabel_->setText(viewport_->hintText());
    if (tool == QStringLiteral("paint") && activePanel_ != QStringLiteral("paint")) setActivePanel(QStringLiteral("paint"));
    if (tool == QStringLiteral("furniture") && activePanel_ != QStringLiteral("items")) setActivePanel(QStringLiteral("items"));
}

void PascalPage::onViewModeChanged(const QString& mode)
{
    updateViewModeButtons();
    if (hintLabel_ && viewport_) hintLabel_->setText(viewport_->hintText());
    Q_UNUSED(mode);
}

void PascalPage::onCameraModeChanged(const QString& mode)
{
    Q_UNUSED(mode);
    updateCameraModeButtons();
    if (hintLabel_ && viewport_) hintLabel_->setText(viewport_->hintText());
    if (viewport_ && viewport_->isFirstPerson() && aiMarkCard_ && !aiMarkCard_->isVisible()) updateMarkCard();
}

void PascalPage::updateCameraModeButtons()
{
    if (!viewport_) return;
    const QString mode = viewport_->cameraMode();
    if (walkButton_) {
        const QSignalBlocker blocker(walkButton_);
        walkButton_->setChecked(mode == QStringLiteral("walk"));
    }
    if (flyButton_) {
        const QSignalBlocker blocker(flyButton_);
        flyButton_->setChecked(mode == QStringLiteral("fly"));
    }
}

void PascalPage::onMarkedSpotChanged()
{
    updateMarkCard();
    if (!viewport_) return;
    if (viewport_->hasMarkedSpot()) {
        if (activePanel_ != QStringLiteral("ai")) setActivePanel(QStringLiteral("ai"));
        if (aiPromptEdit_) aiPromptEdit_->setFocus();
        setStatus(QStringLiteral("Marked %1 — describe what the AI should do here").arg(viewport_->markedSpot().label()));
    } else {
        setStatus(QStringLiteral("Marked spot cleared"));
    }
    if (hintLabel_) hintLabel_->setText(viewport_->hintText());
}

void PascalPage::updateMarkCard()
{
    if (!aiMarkCard_ || !viewport_) return;
    const PascalMarkedSpot mark = viewport_->markedSpot();
    if (!mark.active) {
        aiMarkCard_->setVisible(false);
        if (aiPromptEdit_) aiPromptEdit_->setPlaceholderText(QStringLiteral("e.g. Design a modern 3-bedroom house with a garden, patio and pool"));
        if (aiSendButton_) aiSendButton_->setText(QStringLiteral("Generate plan"));
        return;
    }
    aiMarkCard_->setVisible(true);
    if (aiMarkLabel_) aiMarkLabel_->setText(QStringLiteral("Marked · %1").arg(mark.label()));
    if (aiMarkDetail_) aiMarkDetail_->setText(mark.detail());
    const QStringList suggestions = pascalMarkSuggestions(mark, doc_);
    for (int i = 0; i < aiMarkSuggestionButtons_.size(); ++i) {
        QPushButton* chip = aiMarkSuggestionButtons_.at(i);
        if (i < suggestions.size()) {
            chip->setText(suggestions.at(i));
            chip->setVisible(true);
        } else {
            chip->setVisible(false);
        }
    }
    const bool hasScene = doc_ && !doc_->nodes().isEmpty();
    if (aiPromptEdit_) {
        aiPromptEdit_->setPlaceholderText(hasScene
            ? QStringLiteral("Describe the work at this marked spot…")
            : QStringLiteral("e.g. Design a modern 3-bedroom house with a garden, patio and pool"));
    }
    if (aiSendButton_) aiSendButton_->setText(hasScene ? QStringLiteral("Apply at marked spot") : QStringLiteral("Generate plan"));
}

void PascalPage::onCursorMoved(double x, double z)
{
    if (coordsLabel_) coordsLabel_->setText(QStringLiteral("X %1  ·  Z %2").arg(x, 0, 'f', 2).arg(z, 0, 'f', 2));
    if (measureLabel_ && viewport_ && viewport_->tool() == QStringLiteral("measure"))
        measureLabel_->setText(viewport_->measurementText());
}

void PascalPage::onStatusMessage(const QString& message)
{
    setStatus(message);
}

void PascalPage::onItemSelectionChanged()
{
    if (updatingUi_ || !itemList_) return;
    QListWidgetItem* item = itemList_->currentItem();
    if (!item) return;
    const QString id = item->data(Qt::UserRole).toString();
    const PascalCatalogItem* ci = pascalCatalogItem(id);
    if (!ci) return;
    viewport_->setFurnitureItem(id);
    setActiveTool(QStringLiteral("furniture"));
    if (itemDetailLabel_) {
        itemDetailLabel_->setText(QStringLiteral("%1 · %2 × %3 × %4 m · %5\nClick in the viewport to place it. Right-drag to orbit while placing.")
                                      .arg(ci->name)
                                      .arg(ci->width, 0, 'f', 2)
                                      .arg(ci->depth, 0, 'f', 2)
                                      .arg(ci->height, 0, 'f', 2)
                                      .arg(ci->category));
    }
    setStatus(QStringLiteral("Selected %1 — click in the viewport to place").arg(ci->name));
}

void PascalPage::onInspectorEdited()
{
    if (updatingInspector_ || !doc_) return;
    const PascalNode* current = doc_->selectedNode();
    if (!current) return;
    PascalNode updated = *current;
    updated.name = inspName_->text().trimmed().isEmpty() ? current->name : inspName_->text().trimmed();
    updated.levelId = inspLevel_->currentData().toString();
    updated.material = inspMaterial_->currentData().toString();
    const double newX = inspX_->value();
    const double newZ = inspZ_->value();
    const QPointF delta(newX - current->position.x, newZ - current->position.z);
    updated.position.x = newX;
    updated.position.z = newZ;
    updated.position.y = inspY_->value();
    updated.rotation = inspRotation_->value();
    updated.width = qMax(0.02, inspWidth_->value());
    updated.depth = qMax(0.02, inspDepth_->value());
    updated.height = qMax(0.01, inspHeight_->value());
    updated.thickness = qMax(0.01, inspThickness_->value());
    updated.sill = qMax(0.0, inspSill_->value());
    updated.visible = inspVisible_->isChecked();
    updated.locked = inspLocked_->isChecked();
    if (updated.type == PascalNodeType::Wall) {
        updated.start += delta;
        updated.end += delta;
    } else if (updated.type == PascalNodeType::Room) {
        updated.area = updated.width * updated.depth;
        updated.footprint = {QPointF(newX - updated.width / 2.0, newZ - updated.depth / 2.0),
                             QPointF(newX + updated.width / 2.0, newZ - updated.depth / 2.0),
                             QPointF(newX + updated.width / 2.0, newZ + updated.depth / 2.0),
                             QPointF(newX - updated.width / 2.0, newZ + updated.depth / 2.0)};
    } else if (updated.type == PascalNodeType::Slab || updated.type == PascalNodeType::Roof) {
        if (!updated.footprint.isEmpty()) {
            updated.footprint = {QPointF(newX - updated.width / 2.0, newZ - updated.depth / 2.0),
                                 QPointF(newX + updated.width / 2.0, newZ - updated.depth / 2.0),
                                 QPointF(newX + updated.width / 2.0, newZ + updated.depth / 2.0),
                                 QPointF(newX - updated.width / 2.0, newZ + updated.depth / 2.0)};
        }
    } else if (!updated.footprint.isEmpty() && (std::abs(delta.x()) > 1e-6 || std::abs(delta.y()) > 1e-6)) {
        for (QPointF& p : updated.footprint) p += delta;
    }
    auto nearlyEqual = [](double a, double b) { return std::abs(a - b) < 1e-6; };
    const bool changed = updated.name != current->name || updated.levelId != current->levelId
        || updated.material != current->material
        || !nearlyEqual(updated.position.x, current->position.x)
        || !nearlyEqual(updated.position.y, current->position.y)
        || !nearlyEqual(updated.position.z, current->position.z)
        || !nearlyEqual(updated.rotation, current->rotation)
        || !nearlyEqual(updated.width, current->width)
        || !nearlyEqual(updated.depth, current->depth)
        || !nearlyEqual(updated.height, current->height)
        || !nearlyEqual(updated.thickness, current->thickness)
        || !nearlyEqual(updated.sill, current->sill)
        || updated.visible != current->visible || updated.locked != current->locked;
    if (!changed) return;
    updatingInspector_ = true;
    const bool ok = doc_->updateNode(updated, true);
    updatingInspector_ = false;
    if (ok) {
        updateInspector();
        setStatus(QStringLiteral("Updated %1").arg(updated.name));
    }
}

void PascalPage::onEnvironmentEdited()
{
    if (updatingUi_ || !doc_) return;
    PascalEnvironment env = doc_->environment();
    env.sunTime = envSunTime_->value() / 10.0;
    env.sunAzimuth = envSunAzimuth_->value();
    env.sunAltitude = envSunAltitude_->value();
    env.exposure = envExposure_->value() / 100.0;
    env.ambient = envAmbient_->value() / 100.0;
    env.skyPreset = envSkyPreset_->currentData().toString();
    env.groundMaterial = envGroundMaterial_->currentData().toString();
    env.showGrid = envShowGrid_->isChecked();
    env.snapToGrid = envSnap_->isChecked();
    env.snapSize = envSnapSize_->value();
    env.showWallsBelow = envShowWallsBelow_->isChecked();
    if (envSunTimeValue_) envSunTimeValue_->setText(QStringLiteral("%1:%2").arg(int(env.sunTime)).arg(qRound((env.sunTime - int(env.sunTime)) * 60.0), 2, 10, QLatin1Char('0')));
    if (envSunAzimuthValue_) envSunAzimuthValue_->setText(QStringLiteral("%1°").arg(qRound(env.sunAzimuth)));
    if (envSunAltitudeValue_) envSunAltitudeValue_->setText(QStringLiteral("%1°").arg(qRound(env.sunAltitude)));
    if (envExposureValue_) envExposureValue_->setText(QStringLiteral("×%1").arg(env.exposure, 0, 'f', 2));
    if (envAmbientValue_) envAmbientValue_->setText(QStringLiteral("%1%").arg(qRound(env.ambient * 100.0)));
    doc_->setEnvironment(env, false);
    if (viewport_) {
        viewport_->setGridVisible(env.showGrid);
        viewport_->setSnapEnabled(env.snapToGrid);
        viewport_->update();
    }
    updateViewBarToggles();
}

void PascalPage::onMapSearch()
{
    if (!openMap_ || !mapSearchEdit_) return;
    const QString query = mapSearchEdit_->text().trimmed();
    if (query.isEmpty()) {
        if (mapStatusLabel_) mapStatusLabel_->setText(QStringLiteral("Enter a place, address or landmark to search."));
        mapSearchEdit_->setFocus();
        return;
    }
    if (mapSearchButton_) mapSearchButton_->setEnabled(false);
    if (mapStatusLabel_) mapStatusLabel_->setText(QStringLiteral("Searching OpenStreetMap for “%1”…").arg(query));
    setStatus(QStringLiteral("Searching OpenStreetMap for “%1”…").arg(query));
    openMap_->search(query);
}

void PascalPage::onMapResultSelected()
{
    if (updatingUi_ || !mapResultsList_ || !mapWidget_) return;
    QListWidgetItem* item = mapResultsList_->currentItem();
    if (!item) return;
    const int index = item->data(Qt::UserRole).toInt();
    if (index < 0 || index >= mapSearchResults_.size()) return;
    const OpenMapPlace& place = mapSearchResults_.at(index);
    pendingLocation_ = PascalGeoLocation();
    pendingLocation_.valid = true;
    pendingLocation_.name = place.name;
    pendingLocation_.displayName = place.displayName;
    pendingLocation_.provider = openMap_ ? openMap_->providerLabel() : QStringLiteral("OpenStreetMap");
    pendingLocation_.latitude = place.latitude;
    pendingLocation_.longitude = place.longitude;
    pendingLocation_.zoom = 18;
    hasPendingLocation_ = true;
    mapWidget_->setCenter(place.latitude, place.longitude, 18);
    mapWidget_->setSelected(place.latitude, place.longitude, true, place.name);
    updateMapPanel();
    if (mapStatusLabel_) {
        mapStatusLabel_->setText(QStringLiteral("Selected %1 — press Visualize building here.").arg(place.name));
    }
    setStatus(QStringLiteral("Location selected: %1").arg(place.name));
}

void PascalPage::onMapClicked(double latitude, double longitude)
{
    if (!mapWidget_ || !openMap_) return;
    pendingLocation_ = PascalGeoLocation();
    pendingLocation_.valid = true;
    pendingLocation_.name = OpenMapClient::formatCoordinates(latitude, longitude);
    pendingLocation_.displayName = pendingLocation_.name;
    pendingLocation_.provider = openMap_->providerLabel();
    pendingLocation_.latitude = latitude;
    pendingLocation_.longitude = longitude;
    pendingLocation_.zoom = mapWidget_->zoom();
    hasPendingLocation_ = true;
    mapWidget_->setSelected(latitude, longitude, true, pendingLocation_.name);
    updateMapPanel();
    if (mapStatusLabel_) mapStatusLabel_->setText(QStringLiteral("Looking up this location on OpenStreetMap…"));
    openMap_->reverse(latitude, longitude);
}

void PascalPage::onMapApplyLocation()
{
    if (!doc_ || !hasPendingLocation_ || !pendingLocation_.valid) return;
    PascalGeoLocation loc = pendingLocation_;
    if (loc.name.trimmed().isEmpty()) loc.name = OpenMapClient::formatCoordinates(loc.latitude, loc.longitude);
    if (loc.provider.trimmed().isEmpty()) loc.provider = QStringLiteral("OpenStreetMap");
    loc.zoom = mapWidget_ ? qBound(12, mapWidget_->zoom(), 19) : loc.zoom;
    doc_->setLocation(loc, true);
    PascalEnvironment env = doc_->environment();
    if (!env.showMapContext) {
        env.showMapContext = true;
        doc_->setEnvironment(env, false);
    }
    if (viewport_) viewport_->fitView();
    updateMapPanel();
    const QString label = loc.name.isEmpty() ? OpenMapClient::formatCoordinates(loc.latitude, loc.longitude) : loc.name;
    if (mapStatusLabel_) mapStatusLabel_->setText(QStringLiteral("Building placed at %1 — showing OpenStreetMap context in the viewport.").arg(label));
    setStatus(QStringLiteral("Building placed at %1").arg(label));
}

void PascalPage::onMapClearLocation()
{
    if (!doc_) return;
    doc_->setLocation(PascalGeoLocation(), true);
    hasPendingLocation_ = false;
    pendingLocation_ = PascalGeoLocation();
    if (mapWidget_) mapWidget_->setSelected(0.0, 0.0, false);
    if (viewport_) viewport_->fitView();
    updateMapPanel();
    if (mapStatusLabel_) mapStatusLabel_->setText(QStringLiteral("Location cleared — using local site terrain."));
    setStatus(QStringLiteral("Location cleared"));
}

void PascalPage::onMapContextToggled(bool enabled)
{
    if (updatingUi_ || !doc_) return;
    PascalEnvironment env = doc_->environment();
    if (env.showMapContext == enabled) return;
    env.showMapContext = enabled;
    doc_->setEnvironment(env, false);
    if (viewport_) {
        viewport_->update();
        if (doc_->location().valid) viewport_->fitView();
    }
    setStatus(enabled ? QStringLiteral("Map ground shown in 3D & Floor Plan") : QStringLiteral("Map ground hidden — using local site terrain"));
}

void PascalPage::updateMapPanel()
{
    if (!doc_ || !mapWidget_) return;
    const bool previous = updatingUi_;
    updatingUi_ = true;
    const PascalGeoLocation& loc = doc_->location();
    const QString key = loc.valid
        ? QStringLiteral("%1|%2|%3|%4|%5").arg(loc.latitude, 0, 'f', 6).arg(loc.longitude, 0, 'f', 6)
              .arg(loc.name, loc.displayName).arg(loc.zoom)
        : QStringLiteral("none");
    if (key != syncedLocationKey_) {
        syncedLocationKey_ = key;
        if (loc.valid) {
            pendingLocation_ = loc;
            hasPendingLocation_ = true;
            mapWidget_->setSelected(loc.latitude, loc.longitude, true, loc.name);
            mapWidget_->setCenter(loc.latitude, loc.longitude, qBound(12, loc.zoom, 19));
        } else {
            pendingLocation_ = PascalGeoLocation();
            hasPendingLocation_ = false;
            mapWidget_->setSelected(0.0, 0.0, false);
        }
        if (mapResultsList_) mapResultsList_->setVisible(false);
    }

    double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
    bool any = false;
    auto includeNode = [&](const PascalNode& n) {
        if (!n.footprint.isEmpty()) {
            for (const QPointF& p : n.footprint) {
                minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
                minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
                any = true;
            }
        } else if (n.type == PascalNodeType::Wall) {
            minX = qMin(minX, qMin(n.start.x(), n.end.x()));
            maxX = qMax(maxX, qMax(n.start.x(), n.end.x()));
            minZ = qMin(minZ, qMin(n.start.y(), n.end.y()));
            maxZ = qMax(maxZ, qMax(n.start.y(), n.end.y()));
            any = true;
        }
    };
    for (const PascalNode& n : doc_->nodes()) {
        if (n.type == PascalNodeType::Room || n.type == PascalNodeType::Wall || n.type == PascalNodeType::Roof)
            includeNode(n);
    }
    if (!any) {
        for (const PascalNode& n : doc_->nodes()) {
            if (n.type == PascalNodeType::Slab && !n.extra.value(QStringLiteral("site")).toBool()) includeNode(n);
        }
    }
    const double footprintW = any ? qMax(6.0, maxX - minX) : 14.0;
    const double footprintD = any ? qMax(6.0, maxZ - minZ) : 10.0;
    mapWidget_->setBuildingFootprint(footprintW, footprintD);

    if (mapShowContextCheck_) {
        const QSignalBlocker blocker(mapShowContextCheck_);
        mapShowContextCheck_->setChecked(doc_->environment().showMapContext);
    }
    if (mapCoordsLabel_) {
        if (hasPendingLocation_ && pendingLocation_.valid) {
            const QString coordsText = OpenMapClient::formatCoordinates(pendingLocation_.latitude, pendingLocation_.longitude);
            const QString name = pendingLocation_.name.trimmed().isEmpty() || pendingLocation_.name == coordsText
                ? QStringLiteral("Pinned location") : pendingLocation_.name;
            mapCoordsLabel_->setText(QStringLiteral("Selected: %1\n%2").arg(name, coordsText));
            mapCoordsLabel_->setToolTip(pendingLocation_.displayName);
        } else {
            mapCoordsLabel_->setText(QStringLiteral("No location selected — search for a place or click the map."));
            mapCoordsLabel_->setToolTip(QString());
        }
    }
    if (mapApplyButton_) mapApplyButton_->setEnabled(hasPendingLocation_ && pendingLocation_.valid);
    if (mapClearButton_) mapClearButton_->setEnabled(loc.valid);
    if (mapStatusLabel_ && !hasPendingLocation_) {
        mapStatusLabel_->setText(QStringLiteral("Search for a place or click the map to choose where your building sits."));
    }
    updatingUi_ = previous;
}

void PascalPage::onLevelSelected(int row)
{
    if (updatingUi_ || !doc_ || row < 0 || row >= doc_->levels().size()) return;
    if (row == doc_->activeLevelIndex()) return;
    doc_->setActiveLevel(row);
    setStatus(QStringLiteral("Active level: %1").arg(doc_->levels().at(row).name));
}

void PascalPage::onSceneTreeClicked()
{
    if (!doc_ || !sceneTree_) return;
    QTreeWidgetItem* item = sceneTree_->currentItem();
    if (!item) return;
    const QString data = item->data(0, Qt::UserRole).toString();
    if (data.startsWith(QStringLiteral("level:"))) {
        const int index = data.mid(6).toInt();
        doc_->setActiveLevel(index);
    } else if (!data.isEmpty()) {
        doc_->selectNode(data);
        viewport_->update();
        setStatus(QStringLiteral("Selected %1").arg(item->text(0)));
    }
}

void PascalPage::onPanelButton(const QString& panel)
{
    setActivePanel(panel);
}

void PascalPage::onTemplateClicked(const QString& id)
{
    QString prompt;
    if (id == QStringLiteral("house")) prompt = QStringLiteral("Design a modern 3-bedroom family house with a garden and patio");
    else if (id == QStringLiteral("apartment")) prompt = QStringLiteral("Design a modern city apartment with 2 bedrooms and an open living space");
    else if (id == QStringLiteral("villa")) prompt = QStringLiteral("Design a luxury two-storey villa with a pool, garden and 6 bedrooms");
    else if (id == QStringLiteral("office")) prompt = QStringLiteral("Design a modern open-plan office with meeting rooms, reception and pantry");
    else if (id == QStringLiteral("cafe")) prompt = QStringLiteral("Design a boutique cafe with a bar, dining area, kitchen and outdoor patio");
    else if (id == QStringLiteral("clinic")) prompt = QStringLiteral("Design a modern medical clinic with 4 consult rooms, waiting area and pharmacy");
    else if (id == QStringLiteral("school")) prompt = QStringLiteral("Design a modern school with 3 classrooms, science lab, library and cafeteria");
    else if (id == QStringLiteral("retail")) prompt = QStringLiteral("Design a modern retail boutique store with display floor and stockroom");
    else if (id == QStringLiteral("studio")) prompt = QStringLiteral("Design a creative studio workspace with an open studio, meeting room and kitchenette");
    else prompt = QStringLiteral("Design a modern family house");
    if (aiPromptEdit_) aiPromptEdit_->setPlainText(prompt);
    openFromPrompt(prompt);
    setActivePanel(QStringLiteral("build"));
}

void PascalPage::onAiSend()
{
    if (!aiPromptEdit_) return;
    const QString prompt = aiPromptEdit_->toPlainText().trimmed();
    if (prompt.isEmpty()) {
        setStatus(QStringLiteral("Describe your space first"));
        if (aiPromptEdit_) aiPromptEdit_->setFocus();
        return;
    }
    const QString l = prompt.toLower();
    const bool editIntent = QRegularExpression(QStringLiteral("^\\s*(add|include|put|install|remove|delete|paint|change|turn|make it|give it|move|attach|bigger|smaller|expand|shrink|single storey|two storey|add a floor|add another floor)\\b")).match(l).hasMatch();
    const bool markActive = viewport_ && viewport_->hasMarkedSpot();
    if (doc_->nodes().isEmpty()) {
        openFromPrompt(prompt);
        if (aiStatusLabel_) aiStatusLabel_->setText(QStringLiteral("Generated from your brief"));
    } else if (markActive || editIntent) {
        applyPrompt(prompt);
        if (aiStatusLabel_) aiStatusLabel_->setText(markActive ? QStringLiteral("Applied at marked spot") : QStringLiteral("Plan refined"));
    } else {
        openFromPrompt(prompt);
        if (aiStatusLabel_) aiStatusLabel_->setText(QStringLiteral("Generated from your brief"));
    }
}

void PascalPage::onPlanApply()
{
    QString prompt = planEdit_ ? planEdit_->text().trimmed() : QString();
    if (prompt.isEmpty() && aiPromptEdit_) prompt = aiPromptEdit_->toPlainText().trimmed();
    if (prompt.isEmpty()) {
        setStatus(QStringLiteral("Type a refinement prompt first"));
        return;
    }
    applyPrompt(prompt);
    if (planEdit_) planEdit_->clear();
}

void PascalPage::onUndo()
{
    if (!doc_) return;
    if (doc_->undo()) {
        updateAll();
        setStatus(QStringLiteral("Undone"));
    }
}

void PascalPage::onRedo()
{
    if (!doc_) return;
    if (doc_->redo()) {
        updateAll();
        setStatus(QStringLiteral("Redone"));
    }
}

void PascalPage::onBack()
{
    emit backRequested();
}

void PascalPage::onDuplicateSelected()
{
    if (!doc_) return;
    const QString id = doc_->selectedId();
    if (id.isEmpty()) return;
    const QString newId = doc_->duplicateNode(id);
    if (!newId.isEmpty()) {
        updateAll();
        setStatus(QStringLiteral("Duplicated %1").arg(doc_->node(newId) ? doc_->node(newId)->name : QStringLiteral("element")));
    }
}

void PascalPage::onDeleteSelected()
{
    if (!doc_) return;
    const QString id = doc_->selectedId();
    if (id.isEmpty()) return;
    const PascalNode* n = doc_->node(id);
    if (!n) return;
    if (n->locked) {
        setStatus(QStringLiteral("%1 is locked").arg(n->name));
        return;
    }
    const QString name = n->name;
    if (doc_->removeNode(id)) {
        updateAll();
        setStatus(QStringLiteral("Deleted %1").arg(name));
    }
}

void PascalPage::onAddLevel()
{
    if (!doc_) return;
    const QVector<PascalLevel>& levels = doc_->levels();
    double elevation = 0.0;
    if (!levels.isEmpty()) {
        const PascalLevel& top = levels.last();
        elevation = top.elevation + top.height;
    }
    const QString id = doc_->addLevel(QStringLiteral("Level %1").arg(levels.size() + 1), elevation, 3.0);
    Q_UNUSED(id);
    doc_->setActiveLevel(doc_->levels().size() - 1);
    updateAll();
    setStatus(QStringLiteral("Added %1").arg(doc_->activeLevel().name));
}

void PascalPage::onRemoveLevel()
{
    if (!doc_) return;
    if (doc_->levels().size() <= 1) {
        setStatus(QStringLiteral("At least one level is required"));
        return;
    }
    const int index = doc_->activeLevelIndex();
    const QString name = doc_->levels().at(index).name;
    if (doc_->removeLevel(index)) {
        updateAll();
        setStatus(QStringLiteral("Removed %1").arg(name));
    }
}

QString PascalPage::defaultSaveDir() const
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty()) dir = QDir::homePath();
    dir += QStringLiteral("/LazyCoder Studio");
    QDir().mkpath(dir);
    return dir;
}

void PascalPage::onSave()
{
    if (!doc_) return;
    QString safe = doc_->scene().name;
    safe.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9 _-]")), QString());
    safe = safe.trimmed().replace(QLatin1Char(' '), QLatin1Char('-'));
    if (safe.isEmpty()) safe = QStringLiteral("lazycoder-studio-scene");
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save LazyCoder Studio scene"),
                                                      defaultSaveDir() + QLatin1Char('/') + safe + QStringLiteral(".lcstudio.json"),
                                                      QStringLiteral("LazyCoder Studio scenes (*.json)"));
    if (path.isEmpty()) return;
    QString finalPath = path;
    if (!finalPath.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) finalPath += QStringLiteral(".json");
    QString error;
    if (saveSceneTo(finalPath, &error)) setStatus(QStringLiteral("Saved %1").arg(QFileInfo(finalPath).fileName()));
    else setStatus(error);
}

void PascalPage::onOpen()
{
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Open LazyCoder Studio scene"),
                                                      defaultSaveDir(), QStringLiteral("LazyCoder Studio scenes (*.json)"));
    if (path.isEmpty()) return;
    QString error;
    if (loadSceneFrom(path, &error)) setStatus(QStringLiteral("Opened %1").arg(QFileInfo(path).fileName()));
    else {
        setStatus(error);
        QMessageBox::warning(this, QStringLiteral("Could not open scene"), error);
    }
}

void PascalPage::onNewBlank()
{
    if (!doc_) return;
    if (viewport_) viewport_->clearMark();
    doc_->reset();
    lastSummary_.clear();
    currentPrompt_.clear();
    if (aiOutputLabel_) aiOutputLabel_->clear();
    if (aiPromptEdit_) aiPromptEdit_->clear();
    if (aiStatusLabel_) aiStatusLabel_->setText(QStringLiteral("Ready to plan"));
    updateAll();
    fitView();
    setActivePanel(QStringLiteral("build"));
    setStatus(QStringLiteral("New blank scene"));
}

void PascalPage::onExportJson()
{
    onSave();
}

void PascalPage::onExportObj()
{
    if (!doc_) return;
    QString safe = doc_->scene().name;
    safe.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9 _-]")), QString());
    safe = safe.trimmed().replace(QLatin1Char(' '), QLatin1Char('-'));
    if (safe.isEmpty()) safe = QStringLiteral("lazycoder-studio-model");
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export OBJ model"),
                                                      defaultSaveDir() + QLatin1Char('/') + safe + QStringLiteral(".obj"),
                                                      QStringLiteral("Wavefront OBJ (*.obj)"));
    if (path.isEmpty()) return;
    QString error;
    if (exportObjTo(path, &error)) setStatus(QStringLiteral("Exported OBJ: %1").arg(QFileInfo(path).fileName()));
    else setStatus(error);
}

void PascalPage::onExportSvg()
{
    if (!doc_) return;
    QString safe = doc_->scene().name;
    safe.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9 _-]")), QString());
    safe = safe.trimmed().replace(QLatin1Char(' '), QLatin1Char('-'));
    if (safe.isEmpty()) safe = QStringLiteral("lazycoder-studio-plan");
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export floor plan SVG"),
                                                      defaultSaveDir() + QLatin1Char('/') + safe + QStringLiteral(".svg"),
                                                      QStringLiteral("SVG floor plan (*.svg)"));
    if (path.isEmpty()) return;
    QString error;
    if (exportSvgTo(path, &error)) setStatus(QStringLiteral("Exported SVG: %1").arg(QFileInfo(path).fileName()));
    else setStatus(error);
}

void PascalPage::onExportPng()
{
    if (!doc_ || !viewport_) return;
    QString safe = doc_->scene().name;
    safe.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9 _-]")), QString());
    safe = safe.trimmed().replace(QLatin1Char(' '), QLatin1Char('-'));
    if (safe.isEmpty()) safe = QStringLiteral("lazycoder-studio-view");
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export viewport PNG"),
                                                      defaultSaveDir() + QLatin1Char('/') + safe + QStringLiteral(".png"),
                                                      QStringLiteral("PNG image (*.png)"));
    if (path.isEmpty()) return;
    if (exportPngTo(path)) setStatus(QStringLiteral("Exported PNG: %1").arg(QFileInfo(path).fileName()));
    else setStatus(QStringLiteral("Could not export PNG"));
}

QString PascalPage::openFromPrompt(const QString& prompt)
{
    if (!doc_) return QString();
    if (viewport_) viewport_->clearMark();
    currentPrompt_ = prompt.trimmed();
    lastSummary_ = generatePlan(doc_, currentPrompt_);
    doc_->clearSelection();
    updateAll();
    fitView();
    if (aiOutputLabel_) aiOutputLabel_->setText(lastSummary_);
    if (aiStatusLabel_) aiStatusLabel_->setText(QStringLiteral("Generated from your brief"));
    if (aiPromptEdit_ && aiPromptEdit_->toPlainText().trimmed().isEmpty()) aiPromptEdit_->setPlainText(currentPrompt_);
    emit planGenerated(currentPrompt_, lastSummary_);
    emit statusMessage(QStringLiteral("LazyCoder Studio: %1").arg(doc_->scene().name));
    return lastSummary_;
}

QString PascalPage::applyPrompt(const QString& prompt)
{
    if (!doc_) return QString();
    const QString trimmed = prompt.trimmed();
    if (trimmed.isEmpty()) return lastSummary_;
    if (doc_->nodes().isEmpty()) return openFromPrompt(trimmed);
    const PascalMarkedSpot mark = viewport_ ? viewport_->markedSpot() : PascalMarkedSpot();
    currentPrompt_ = trimmed;
    lastSummary_ = mark.active ? applyPromptEditAt(doc_, trimmed, mark) : applyPromptEdit(doc_, trimmed);
    updateAll();
    if (!viewport_ || !viewport_->isFirstPerson()) fitView();
    if (mark.active && viewport_) viewport_->refreshMarkedSpot();
    if (aiOutputLabel_) aiOutputLabel_->setText(lastSummary_);
    if (aiStatusLabel_) aiStatusLabel_->setText(mark.active ? QStringLiteral("Applied at marked spot") : QStringLiteral("Plan updated"));
    emit planGenerated(trimmed, lastSummary_);
    emit statusMessage(QStringLiteral("LazyCoder Studio: %1").arg(lastSummary_.section(QLatin1Char('\n'), 0, 0)));
    return lastSummary_;
}

bool PascalPage::saveSceneTo(const QString& path, QString* error)
{
    if (!doc_) return false;
    const bool ok = doc_->saveToFile(path, error);
    if (ok) setStatus(QStringLiteral("Saved %1").arg(QFileInfo(path).fileName()));
    return ok;
}

bool PascalPage::loadSceneFrom(const QString& path, QString* error)
{
    if (!doc_) return false;
    const bool ok = doc_->loadFromFile(path, error);
    if (ok) {
        if (viewport_) viewport_->clearMark();
        lastSummary_ = doc_->summaryText();
        currentPrompt_ = doc_->scene().prompt;
        updateAll();
        fitView();
        if (aiOutputLabel_) aiOutputLabel_->setText(lastSummary_);
        if (aiPromptEdit_ && !currentPrompt_.isEmpty()) aiPromptEdit_->setPlainText(currentPrompt_);
        setStatus(QStringLiteral("Loaded %1").arg(QFileInfo(path).fileName()));
    }
    return ok;
}

bool PascalPage::exportObjTo(const QString& path, QString* error)
{
    if (!doc_) return false;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("Could not write %1: %2").arg(path, file.errorString());
        return false;
    }
    file.write(doc_->exportObj().toUtf8());
    return true;
}

bool PascalPage::exportSvgTo(const QString& path, QString* error)
{
    if (!doc_) return false;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("Could not write %1: %2").arg(path, file.errorString());
        return false;
    }
    file.write(doc_->exportSvg().toUtf8());
    return true;
}

bool PascalPage::exportPngTo(const QString& path)
{
    if (!viewport_) return false;
    const QPixmap pix = viewport_->grab();
    return !pix.isNull() && pix.save(path);
}

void PascalPage::setActivePanel(const QString& panel)
{
    static const QStringList order{QStringLiteral("build"), QStringLiteral("items"), QStringLiteral("site"),
                                   QStringLiteral("paint"), QStringLiteral("levels"), QStringLiteral("scenes"),
                                   QStringLiteral("ai")};
    const int index = order.indexOf(panel);
    if (index < 0 || !panelStack_) return;
    activePanel_ = panel;
    panelStack_->setCurrentIndex(index);
    if (QAbstractButton* btn = railButtons_.value(panel)) btn->setChecked(true);
    if (panel == QStringLiteral("items")) updateItemsList();
    else if (panel == QStringLiteral("levels")) updateLevels();
    else if (panel == QStringLiteral("paint")) updatePaintSwatches();
    else if (panel == QStringLiteral("ai") && aiPromptEdit_) aiPromptEdit_->setFocus();
}

void PascalPage::setActiveTool(const QString& tool)
{
    if (!viewport_) return;
    viewport_->setTool(tool);
    updateToolButtons();
    if (hintLabel_ && viewport_) hintLabel_->setText(viewport_->hintText());
    if (tool == QStringLiteral("paint") && activePanel_ != QStringLiteral("paint")) setActivePanel(QStringLiteral("paint"));
    if (tool == QStringLiteral("furniture") && activePanel_ != QStringLiteral("items")) setActivePanel(QStringLiteral("items"));
}

void PascalPage::setViewMode(const QString& mode)
{
    if (!viewport_) return;
    viewport_->setViewMode(mode);
    updateViewModeButtons();
    updateCameraModeButtons();
    if (hintLabel_) hintLabel_->setText(viewport_->hintText());
}

void PascalPage::setCameraMode(const QString& mode)
{
    if (!viewport_) return;
    viewport_->setCameraMode(mode);
}

void PascalPage::fitView()
{
    if (viewport_) viewport_->fitView();
}

void PascalPage::focusViewport()
{
    if (viewport_) viewport_->setFocus();
}

bool PascalPage::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == viewport_ && event->type() == QEvent::Resize && dock_) {
        updateDockDensity();
        dock_->adjustSize();
        const int x = (viewport_->width() - dock_->width()) / 2;
        const int y = viewport_->height() - dock_->height() - 16;
        dock_->move(qMax(8, x), qMax(8, y));
        dock_->raise();
    }
    return QWidget::eventFilter(watched, event);
}

void PascalPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (!property("pascalInitialFit").toBool()) {
        setProperty("pascalInitialFit", true);
        QTimer::singleShot(0, this, [this]() {
            if (viewport_ && dock_) {
                updateDockDensity();
                dock_->adjustSize();
                dock_->move(qMax(8, (viewport_->width() - dock_->width()) / 2),
                            qMax(8, viewport_->height() - dock_->height() - 16));
                dock_->raise();
            }
            if (doc_ && !doc_->nodes().isEmpty()) fitView();
        });
    }
}


void PascalPage::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    updateViewBarDensity();
    updateDockDensity();
}

void PascalPage::updateAll()
{
    updateProjectName();
    updateSummary();
    updateSceneTree();
    updateLevels();
    updateLevelCombo();
    updateInspector();
    updateEnvironmentControls();
    updateMapPanel();
    updateToolButtons();
    updateViewModeButtons();
    updateUndoRedo();
    updateItemsList();
    updatePaintSwatches();
    updateViewBarToggles();
    updateCameraModeButtons();
    updateMarkCard();
    if (hintLabel_ && viewport_) hintLabel_->setText(viewport_->hintText());
}

void PascalPage::updateProjectName()
{
    if (!doc_ || !projectNameEdit_) return;
    const QSignalBlocker blocker(projectNameEdit_);
    projectNameEdit_->setText(doc_->scene().name);
    projectNameEdit_->setCursorPosition(0);
    projectNameEdit_->setToolTip(doc_->scene().name);
}

void PascalPage::refreshProjectNameEdit()
{
    updateProjectName();
}

void PascalPage::updateSummary()
{
    if (!doc_) return;
    const PascalDocument::Stats s = doc_->stats();
    if (planSummary_) {
        QString text = doc_->summaryText();
        const QString prompt = doc_->scene().prompt.trimmed();
        if (!prompt.isEmpty()) text += QStringLiteral("\n\nBrief: ") + prompt;
        planSummary_->setPlainText(text);
    }
    if (sceneStatsLabel_) {
        sceneStatsLabel_->setText(QStringLiteral("%1 levels · %2 rooms · %3 walls\n%4 doors · %5 windows · %6 items · %7 m² floor area")
                                      .arg(s.levels)
                                      .arg(s.rooms)
                                      .arg(s.walls)
                                      .arg(s.doors)
                                      .arg(s.windows)
                                      .arg(s.items)
                                      .arg(s.floorArea, 0, 'f', 1));
    }
    if (viewStatsLabel_) {
        viewStatsLabel_->setText(QStringLiteral("%1 rooms · %2 m² · %3 items").arg(s.rooms).arg(s.floorArea, 0, 'f', 0).arg(s.items));
    }
    if (aiOutputLabel_) {
        if (!lastSummary_.isEmpty()) aiOutputLabel_->setText(lastSummary_);
        else if (!doc_->nodes().isEmpty()) aiOutputLabel_->setText(doc_->summaryText());
        else aiOutputLabel_->clear();
    }
}

void PascalPage::updateSceneTree()
{
    if (!doc_ || !sceneTree_) return;
    const QSignalBlocker blocker(sceneTree_);
    sceneTree_->clear();
    const QString selectedId = doc_->selectedId();
    auto iconKindForType = [](PascalNodeType type) -> QString {
        switch (type) {
        case PascalNodeType::Site: return QStringLiteral("site");
        case PascalNodeType::Building: return QStringLiteral("cube");
        case PascalNodeType::Wall: return QStringLiteral("wall");
        case PascalNodeType::Slab: return QStringLiteral("slab");
        case PascalNodeType::Roof: return QStringLiteral("roof");
        case PascalNodeType::Room: return QStringLiteral("room");
        case PascalNodeType::Door: return QStringLiteral("door");
        case PascalNodeType::Window: return QStringLiteral("window");
        case PascalNodeType::Column: return QStringLiteral("column");
        case PascalNodeType::Stair: return QStringLiteral("stair");
        case PascalNodeType::Furniture: return QStringLiteral("furniture");
        case PascalNodeType::Fence: return QStringLiteral("fence");
        case PascalNodeType::Tree: return QStringLiteral("tree");
        default: return QStringLiteral("cube");
        }
    };
    auto infoForNode = [](const PascalNode& n) -> QString {
        switch (n.type) {
        case PascalNodeType::Room:
            return QStringLiteral("%1 m²").arg(n.area > 0.0 ? n.area : n.width * n.depth, 0, 'f', 1);
        case PascalNodeType::Wall:
            return QStringLiteral("%1 m").arg(std::hypot(n.end.x() - n.start.x(), n.end.y() - n.start.y()), 0, 'f', 1);
        case PascalNodeType::Door:
        case PascalNodeType::Window:
            return QStringLiteral("%1 × %2 m").arg(n.width, 0, 'f', 2).arg(n.height, 0, 'f', 1);
        case PascalNodeType::Furniture:
            return QStringLiteral("%1 × %2 m").arg(n.width, 0, 'f', 1).arg(n.depth, 0, 'f', 1);
        default:
            return pascalNodeTypeName(n.type);
        }
    };
    QTreeWidgetItem* selectedItem = nullptr;
    for (int li = 0; li < doc_->levels().size(); ++li) {
        const PascalLevel& level = doc_->levels().at(li);
        auto* levelItem = new QTreeWidgetItem(sceneTree_);
        levelItem->setText(0, level.name);
        levelItem->setText(1, QStringLiteral("%1 m").arg(level.elevation, 0, 'f', 1));
        levelItem->setData(0, Qt::UserRole, QStringLiteral("level:%1").arg(li));
        levelItem->setIcon(0, studioIcon(QStringLiteral("layers"), toneColor(QStringLiteral("normal")), 16));
        QFont lf = levelItem->font(0);
        lf.setBold(true);
        levelItem->setFont(0, lf);
        if (li == doc_->activeLevelIndex()) levelItem->setForeground(0, QBrush(studioAccent()));
        int childCount = 0;
        for (const PascalNode& n : doc_->nodes()) {
            if (n.levelId != level.id) continue;
            auto* item = new QTreeWidgetItem(levelItem);
            item->setText(0, n.name);
            item->setText(1, infoForNode(n));
            item->setData(0, Qt::UserRole, n.id);
            item->setIcon(0, studioIcon(iconKindForType(n.type), toneColor(QStringLiteral("normal")), 15));
            if (!n.visible) item->setForeground(0, QBrush(toneColor(QStringLiteral("normal"))));
            if (n.id == selectedId) selectedItem = item;
            ++childCount;
        }
        if (childCount == 0) {
            auto* empty = new QTreeWidgetItem(levelItem);
            empty->setText(0, QStringLiteral("Empty level"));
            empty->setForeground(0, QBrush(toneColor(QStringLiteral("normal"))));
        }
        levelItem->setExpanded(true);
    }
    if (selectedItem) {
        sceneTree_->setCurrentItem(selectedItem);
        sceneTree_->scrollToItem(selectedItem);
    }
}

void PascalPage::updateLevels()
{
    if (!doc_ || !levelList_) return;
    const QSignalBlocker blocker(levelList_);
    levelList_->clear();
    for (int i = 0; i < doc_->levels().size(); ++i) {
        const PascalLevel& l = doc_->levels().at(i);
        int count = 0;
        for (const PascalNode& n : doc_->nodes())
            if (n.levelId == l.id) ++count;
        auto* item = new QListWidgetItem(QStringLiteral("%1\n%2 m elevation · %3 m height · %4 elements").arg(l.name).arg(l.elevation, 0, 'f', 1).arg(l.height, 0, 'f', 1).arg(count), levelList_);
        item->setData(Qt::UserRole, i);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(l.visible ? Qt::Checked : Qt::Unchecked);
        if (i == doc_->activeLevelIndex()) levelList_->setCurrentItem(item);
    }
    const PascalLevel& active = doc_->activeLevel();
    double area = 0.0;
    int count = 0;
    for (const PascalNode& n : doc_->nodes()) {
        if (n.levelId != active.id) continue;
        ++count;
        if (n.type == PascalNodeType::Room) area += n.area > 0.0 ? n.area : n.width * n.depth;
    }
    if (levelStatsLabel_) {
        levelStatsLabel_->setText(QStringLiteral("Active: %1\nElevation %2 m · height %3 m\n%4 elements · %5 m² floor area")
                                      .arg(active.name)
                                      .arg(active.elevation, 0, 'f', 1)
                                      .arg(active.height, 0, 'f', 1)
                                      .arg(count)
                                      .arg(area, 0, 'f', 1));
    }
}

void PascalPage::updateLevelCombo()
{
    if (!doc_ || !levelCombo_) return;
    const QSignalBlocker blocker(levelCombo_);
    levelCombo_->clear();
    for (const PascalLevel& l : doc_->levels()) {
        levelCombo_->addItem(QStringLiteral("%1 (%2 m)").arg(l.name).arg(l.elevation, 0, 'f', 1));
    }
    levelCombo_->setCurrentIndex(qBound(0, doc_->activeLevelIndex(), qMax(0, int(doc_->levels().size()) - 1)));
}

void PascalPage::setInspectorEnabled(bool enabled)
{
    if (inspectorForm_) inspectorForm_->setVisible(enabled);
    if (inspectorEmptyLabel_) inspectorEmptyLabel_->setVisible(!enabled);
    if (duplicateButton_) duplicateButton_->setEnabled(enabled);
    if (deleteButton_) deleteButton_->setEnabled(enabled);
}

void PascalPage::updateInspector()
{
    if (!doc_ || !inspectorForm_) return;
    updatingInspector_ = true;
    const PascalNode* n = doc_->selectedNode();
    if (!n) {
        setInspectorEnabled(false);
        updatingInspector_ = false;
        return;
    }
    setInspectorEnabled(true);
    const PascalNode copy = *n;
    {
        const QSignalBlocker b(inspName_);
        inspName_->setText(copy.name);
    }
    QString typeText = pascalNodeTypeName(copy.type);
    if (!typeText.isEmpty()) typeText[0] = typeText.at(0).toUpper();
    if (inspTypeLabel_) inspTypeLabel_->setText(typeText);
    QString subType;
    if (copy.type == PascalNodeType::Room) subType = pascalRoomTypeLabel(copy.roomType);
    else if (copy.type == PascalNodeType::Furniture) subType = copy.category.isEmpty() ? copy.itemType : QStringLiteral("%1 · %2").arg(copy.category, copy.itemType);
    else if (copy.type == PascalNodeType::Roof) subType = QStringLiteral("%1 roof · %2° pitch").arg(copy.roofType).arg(copy.pitch, 0, 'f', 0);
    else if (copy.type == PascalNodeType::Wall) subType = QStringLiteral("%1 wall").arg(copy.wallType);
    else if (copy.type == PascalNodeType::Door || copy.type == PascalNodeType::Window) subType = copy.wallType;
    else if (copy.type == PascalNodeType::Tree) subType = QStringLiteral("Landscape");
    if (inspSubTypeLabel_) inspSubTypeLabel_->setText(subType);

    {
        const QSignalBlocker b(inspLevel_);
        inspLevel_->clear();
        for (const PascalLevel& l : doc_->levels())
            inspLevel_->addItem(l.name, l.id);
        const int idx = inspLevel_->findData(copy.levelId);
        inspLevel_->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    {
        const QSignalBlocker b(inspMaterial_);
        const int idx = inspMaterial_->findData(copy.material);
        inspMaterial_->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    const bool isWall = copy.type == PascalNodeType::Wall;
    const bool isOpening = copy.type == PascalNodeType::Door || copy.type == PascalNodeType::Window;
    const bool isRoom = copy.type == PascalNodeType::Room;
    const bool isSlab = copy.type == PascalNodeType::Slab;
    const bool isRoof = copy.type == PascalNodeType::Roof;
    const bool isSite = copy.type == PascalNodeType::Site;
    const bool isFence = copy.type == PascalNodeType::Fence;
    const bool isFurniture = copy.type == PascalNodeType::Furniture;
    const bool isColumn = copy.type == PascalNodeType::Column;
    const bool isStair = copy.type == PascalNodeType::Stair;
    const bool isTree = copy.type == PascalNodeType::Tree;
    auto setSpin = [&](QDoubleSpinBox* spin, double value, bool enabled) {
        if (!spin) return;
        const QSignalBlocker b(spin);
        spin->setValue(value);
        spin->setEnabled(enabled);
    };
    setSpin(inspX_, copy.position.x, !isSite);
    setSpin(inspZ_, copy.position.z, !isSite);
    setSpin(inspY_, copy.position.y, isFurniture || isTree || isColumn || isStair || isOpening);
    setSpin(inspRotation_, copy.rotation, isFurniture || isTree || isColumn || isStair || isOpening);
    setSpin(inspWidth_, copy.width, isRoom || isSlab || isRoof || isFurniture || isColumn || isStair || isTree || isOpening);
    setSpin(inspDepth_, copy.depth, isRoom || isSlab || isRoof || isFurniture || isColumn || isStair || isTree || isOpening);
    setSpin(inspHeight_, copy.height, !isSite);
    setSpin(inspThickness_, copy.thickness, isWall || isSlab || isFence || isRoof);
    setSpin(inspSill_, copy.sill, isOpening);
    {
        const QSignalBlocker b1(inspVisible_);
        const QSignalBlocker b2(inspLocked_);
        inspVisible_->setChecked(copy.visible);
        inspLocked_->setChecked(copy.locked);
    }
    if (inspInfoLabel_) {
        QString info;
        if (copy.type == PascalNodeType::Wall) {
            info = QStringLiteral("Length %1 m · height %2 m · thickness %3 m")
                       .arg(std::hypot(copy.end.x() - copy.start.x(), copy.end.y() - copy.start.y()), 0, 'f', 2)
                       .arg(copy.height, 0, 'f', 2)
                       .arg(copy.thickness, 0, 'f', 2);
        } else if (isRoom) {
            info = QStringLiteral("Area %1 m² · %2 × %3 m · ceiling %4 m")
                       .arg(copy.area, 0, 'f', 1)
                       .arg(copy.width, 0, 'f', 1)
                       .arg(copy.depth, 0, 'f', 1)
                       .arg(copy.height, 0, 'f', 1);
        } else if (isOpening) {
            info = QStringLiteral("%1 × %2 m · sill %3 m").arg(copy.width, 0, 'f', 2).arg(copy.height, 0, 'f', 2).arg(copy.sill, 0, 'f', 2);
        } else if (isSlab) {
            info = QStringLiteral("Area %1 m² · thickness %2 m").arg(copy.width * copy.depth, 0, 'f', 1).arg(copy.thickness, 0, 'f', 2);
        } else if (isRoof) {
            info = QStringLiteral("%1 × %2 m · pitch %3° · overhang %4 m").arg(copy.width, 0, 'f', 1).arg(copy.depth, 0, 'f', 1).arg(copy.pitch, 0, 'f', 0).arg(copy.overhang, 0, 'f', 2);
        } else if (isFurniture) {
            info = QStringLiteral("%1 × %2 × %3 m · material %4").arg(copy.width, 0, 'f', 2).arg(copy.depth, 0, 'f', 2).arg(copy.height, 0, 'f', 2).arg(pascalMaterial(copy.material).name);
        } else if (isTree) {
            info = QStringLiteral("Canopy %1 m · height %2 m").arg(copy.width, 0, 'f', 1).arg(copy.height, 0, 'f', 1);
        } else if (isStair) {
            info = QStringLiteral("%1 steps · rise %2 m · width %3 m").arg(copy.segments).arg(copy.height, 0, 'f', 1).arg(copy.width, 0, 'f', 1);
        } else if (isFence) {
            info = QStringLiteral("Length %1 m · height %2 m").arg(std::hypot(copy.end.x() - copy.start.x(), copy.end.y() - copy.start.y()), 0, 'f', 2).arg(copy.height, 0, 'f', 1);
        } else if (isSite) {
            info = QStringLiteral("Site terrain · %1 × %2 m").arg(copy.width, 0, 'f', 1).arg(copy.depth, 0, 'f', 1);
        }
        inspInfoLabel_->setText(info);
    }
    updatingInspector_ = false;
}

void PascalPage::updateEnvironmentControls()
{
    if (!doc_ || !envSunTime_) return;
    const bool previous = updatingUi_;
    updatingUi_ = true;
    const PascalEnvironment& env = doc_->environment();
    const QSignalBlocker b1(envSunTime_);
    const QSignalBlocker b2(envSunAzimuth_);
    const QSignalBlocker b3(envSunAltitude_);
    const QSignalBlocker b4(envExposure_);
    const QSignalBlocker b5(envAmbient_);
    const QSignalBlocker b6(envSkyPreset_);
    const QSignalBlocker b7(envGroundMaterial_);
    const QSignalBlocker b8(envShowGrid_);
    const QSignalBlocker b9(envSnap_);
    const QSignalBlocker b10(envShowWallsBelow_);
    const QSignalBlocker b11(envSnapSize_);
    envSunTime_->setValue(qRound(env.sunTime * 10.0));
    envSunAzimuth_->setValue(qRound(env.sunAzimuth));
    envSunAltitude_->setValue(qRound(env.sunAltitude));
    envExposure_->setValue(qRound(env.exposure * 100.0));
    envAmbient_->setValue(qRound(env.ambient * 100.0));
    if (envSunTimeValue_) envSunTimeValue_->setText(QStringLiteral("%1:%2").arg(int(env.sunTime)).arg(qRound((env.sunTime - int(env.sunTime)) * 60.0), 2, 10, QLatin1Char('0')));
    if (envSunAzimuthValue_) envSunAzimuthValue_->setText(QStringLiteral("%1°").arg(qRound(env.sunAzimuth)));
    if (envSunAltitudeValue_) envSunAltitudeValue_->setText(QStringLiteral("%1°").arg(qRound(env.sunAltitude)));
    if (envExposureValue_) envExposureValue_->setText(QStringLiteral("×%1").arg(env.exposure, 0, 'f', 2));
    if (envAmbientValue_) envAmbientValue_->setText(QStringLiteral("%1%").arg(qRound(env.ambient * 100.0)));
    int skyIdx = envSkyPreset_->findData(env.skyPreset);
    envSkyPreset_->setCurrentIndex(skyIdx >= 0 ? skyIdx : 0);
    int groundIdx = envGroundMaterial_->findData(env.groundMaterial);
    envGroundMaterial_->setCurrentIndex(groundIdx >= 0 ? groundIdx : 0);
    envShowGrid_->setChecked(env.showGrid);
    envSnap_->setChecked(env.snapToGrid);
    envShowWallsBelow_->setChecked(env.showWallsBelow);
    envSnapSize_->setValue(env.snapSize);
    if (viewport_) {
        viewport_->setGridVisible(env.showGrid);
        viewport_->setSnapEnabled(env.snapToGrid);
    }
    updatingUi_ = previous;
    updateViewBarToggles();
}

void PascalPage::updateToolButtons()
{
    if (!viewport_) return;
    const QString tool = viewport_->tool();
    for (auto it = toolButtons_.constBegin(); it != toolButtons_.constEnd(); ++it) {
        const QSignalBlocker blocker(it.value());
        it.value()->setChecked(it.key() == tool);
    }
    for (auto it = dockButtons_.constBegin(); it != dockButtons_.constEnd(); ++it) {
        const QSignalBlocker blocker(it.value());
        it.value()->setChecked(it.key() == tool);
    }
}

void PascalPage::updateViewModeButtons()
{
    if (!viewport_) return;
    const QString mode = viewport_->viewMode();
    if (mode3DButton_) mode3DButton_->setChecked(mode == QStringLiteral("3d"));
    if (mode2DButton_) mode2DButton_->setChecked(mode == QStringLiteral("2d"));
    if (modeOrthoButton_) modeOrthoButton_->setChecked(mode == QStringLiteral("ortho"));
}

void PascalPage::updateUndoRedo()
{
    if (!doc_) return;
    if (undoButton_) undoButton_->setEnabled(doc_->canUndo());
    if (redoButton_) redoButton_->setEnabled(doc_->canRedo());
}

void PascalPage::updateItemsList()
{
    if (!itemList_ || updatingUi_) return;
    const bool previous = updatingUi_;
    updatingUi_ = true;
    const QString query = itemSearch_ ? itemSearch_->text().trimmed().toLower() : QString();
    const QString category = itemCategory_ ? itemCategory_->currentText() : QStringLiteral("All");
    itemList_->clear();
    for (const PascalCatalogItem& ci : pascalCatalog()) {
        if (category != QStringLiteral("All") && ci.category != category) continue;
        if (!query.isEmpty()) {
            const QString haystack = (ci.name + QLatin1Char(' ') + ci.category + QLatin1Char(' ') + ci.id).toLower();
            if (!haystack.contains(query)) continue;
        }
        auto* item = new QListWidgetItem(colorSwatchIcon(pascalMaterialColor(ci.material), 20),
                                         QStringLiteral("%1\n%2 × %3 × %4 m · %5").arg(ci.name).arg(ci.width, 0, 'f', 2).arg(ci.depth, 0, 'f', 2).arg(ci.height, 0, 'f', 2).arg(ci.category));
        item->setData(Qt::UserRole, ci.id);
        item->setToolTip(QStringLiteral("Place %1").arg(ci.name));
        itemList_->addItem(item);
    }
    updatingUi_ = previous;
}

void PascalPage::updatePaintSwatches()
{
    if (!viewport_) return;
    const QString current = viewport_->paintMaterial();
    for (auto it = paintButtons_.constBegin(); it != paintButtons_.constEnd(); ++it) {
        const QSignalBlocker blocker(it.value());
        it.value()->setChecked(it.key() == current);
    }
    if (paintCurrentLabel_) {
        paintCurrentLabel_->setText(QStringLiteral("Active material: %1").arg(pascalMaterial(current).name));
    }
}

void PascalPage::updateViewBarDensity()
{
    const bool compact = width() < 1400;
    if (compact == viewBarCompact_) return;
    viewBarCompact_ = compact;
    if (viewStatsLabel_) viewStatsLabel_->setVisible(!compact);
    const QVector<QPushButton*> toggles{toggleGrid_, toggleCutaway_, toggleXray_, toggleExploded_,
                                        toggleRoof_, toggleLabels_, toggleDims_};
    for (QPushButton* btn : toggles) {
        if (!btn) continue;
        if (compact) {
            btn->setText(QString());
            btn->setFixedSize(28, 28);
        } else {
            btn->setMinimumWidth(0);
            btn->setMaximumWidth(QWIDGETSIZE_MAX);
            btn->setFixedHeight(28);
            btn->setText(btn->property("fullText").toString());
        }
    }
}

void PascalPage::updateDockDensity()
{
    if (!dock_ || !viewport_) return;
    const bool compact = viewport_->width() < 690;
    if (dock_->property("compactDock").toBool() == compact && dock_->property("compactDock").isValid()) return;
    dock_->setProperty("compactDock", compact);
    if (auto* box = qobject_cast<QHBoxLayout*>(dock_->layout())) {
        const int side = compact ? 4 : 6;
        box->setContentsMargins(side, 5, side, 5);
        box->setSpacing(compact ? 2 : 3);
    }
    dock_->style()->unpolish(dock_);
    dock_->style()->polish(dock_);
    const QList<QPushButton*> buttons = dock_->findChildren<QPushButton*>();
    for (QPushButton* btn : buttons) {
        btn->style()->unpolish(btn);
        btn->style()->polish(btn);
    }
    dock_->adjustSize();
}

void PascalPage::updateViewBarToggles()
{
    if (!doc_ || !toggleGrid_) return;
    const bool previous = updatingUi_;
    updatingUi_ = true;
    const PascalEnvironment& env = doc_->environment();
    const QSignalBlocker b1(toggleGrid_);
    const QSignalBlocker b2(toggleCutaway_);
    const QSignalBlocker b3(toggleXray_);
    const QSignalBlocker b4(toggleExploded_);
    const QSignalBlocker b5(toggleRoof_);
    const QSignalBlocker b6(toggleLabels_);
    const QSignalBlocker b7(toggleDims_);
    toggleGrid_->setChecked(env.showGrid);
    toggleCutaway_->setChecked(env.cutaway);
    toggleXray_->setChecked(env.xray);
    toggleExploded_->setChecked(env.exploded);
    toggleRoof_->setChecked(env.showRoof);
    toggleLabels_->setChecked(env.showRoomLabels);
    toggleDims_->setChecked(env.showDimensions);
    updatingUi_ = previous;
}

void PascalPage::setStatus(const QString& message)
{
    if (message.isEmpty()) return;
    lastStatus_ = message;
    emit statusMessage(message);
    if (hintLabel_) {
        hintLabel_->setText(message);
        const QString token = message;
        QTimer::singleShot(3200, this, [this, token]() {
            if (hintLabel_ && lastStatus_ == token && viewport_) hintLabel_->setText(viewport_->hintText());
        });
    }
}

} // namespace lazycoder::pascal

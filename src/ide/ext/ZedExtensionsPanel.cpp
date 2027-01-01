#include "ide/ext/ZedExtensionsPanel.h"

#include "core/theme.h"
#include "ide/ext/ZedExtensionHost.h"
#include "ide/ui/Icons.h"
#include "ide/ui/ThemeManager.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTabBar>
#include <QTextBrowser>
#include <QTextDocument>
#include <QVBoxLayout>

namespace {

constexpr const char *kPublisherName = "LazyCode";

QString formatBytes(qint64 bytes)
{
    if (bytes <= 0) return QString();
    if (bytes < 1024) return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024) return QStringLiteral("%1 KB").arg(double(bytes) / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
}

QString categoryGroup(const ExtensionCatalogEntry &entry)
{
    for (const QString &cat : entry.categories) {
        if (cat.compare(QStringLiteral("Frameworks"), Qt::CaseInsensitive) == 0)
            return QStringLiteral("Frameworks");
        if (cat.compare(QStringLiteral("Tools"), Qt::CaseInsensitive) == 0)
            return QStringLiteral("Tools");
        if (cat.compare(QStringLiteral("Programming Languages"), Qt::CaseInsensitive) == 0)
            return QStringLiteral("Programming Languages");
    }
    return entry.categories.value(0, QStringLiteral("Other"));
}

void paintVerifiedBadge(QPainter &p, const QRectF &r)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    // Crisp VS Code-style verified blue circle + white check.
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x2F, 0x81, 0xF7));
    p.drawEllipse(r);
    QPainterPath check;
    const qreal w = r.width();
    const qreal h = r.height();
    check.moveTo(r.left() + w * 0.27, r.top() + h * 0.52);
    check.lineTo(r.left() + w * 0.44, r.top() + h * 0.69);
    check.lineTo(r.left() + w * 0.74, r.top() + h * 0.34);
    p.setPen(QPen(Qt::white, qMax<qreal>(1.4, w * 0.14), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(check);
    p.restore();
}

QPixmap verifiedTickPixmap(int size)
{
    const qreal dpr = 2.0;
    QPixmap pm(int(size * dpr), int(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    paintVerifiedBadge(p, QRectF(0.5, 0.5, size - 1.0, size - 1.0));
    return pm;
}

void drawVectorLogo(QPainter &p, const QRectF &box, const QString &id, const QString &name)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal s = qMin(box.width(), box.height());
    p.translate(box.center().x() - s / 2.0, box.center().y() - s / 2.0);
    p.scale(s / 64.0, s / 64.0);

    const QString key = id.toLower();
    if (key == QStringLiteral("python")) {
        // Classic Python blue + yellow interlocking rounded shapes.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x37, 0x76, 0xAB));
        p.drawRoundedRect(QRectF(16, 6, 30, 26), 9, 9);
        p.drawRoundedRect(QRectF(6, 20, 32, 22), 8, 8);
        p.setBrush(QColor(0xFF, 0xD4, 0x3B));
        p.drawRoundedRect(QRectF(18, 32, 30, 26), 9, 9);
        p.drawRoundedRect(QRectF(26, 22, 32, 22), 8, 8);
        // Inner cutouts & eyes.
        p.setBrush(QColor(0x37, 0x76, 0xAB));
        p.drawRoundedRect(QRectF(16, 17, 28, 15), 5, 5);
        p.setBrush(QColor(0xFF, 0xD4, 0x3B));
        p.drawRoundedRect(QRectF(20, 32, 28, 15), 5, 5);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(24, 14), 2.8, 2.8);
        p.drawEllipse(QPointF(40, 50), 2.8, 2.8);
    } else if (key == QStringLiteral("rust")) {
        // Rust gear + R emblem.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x2B, 0x2B, 0x2F));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        p.translate(32, 32);
        p.setBrush(QColor(0xDE, 0xA5, 0x84));
        for (int i = 0; i < 12; ++i) {
            p.save();
            p.rotate(i * 30.0);
            p.drawRect(QRectF(-3.2, -23.5, 6.4, 7.0));
            p.restore();
        }
        p.drawEllipse(QPointF(0, 0), 19.5, 19.5);
        p.setBrush(QColor(0x2B, 0x2B, 0x2F));
        p.drawEllipse(QPointF(0, 0), 14.5, 14.5);
        QFont f;
        f.setBold(true);
        f.setPixelSize(24);
        f.setFamily(QStringLiteral("Serif"));
        p.setFont(f);
        p.setPen(QColor(0xF5, 0xF5, 0xF5));
        p.drawText(QRectF(-16, -15, 32, 30), Qt::AlignCenter, QStringLiteral("R"));
    } else if (key == QStringLiteral("go")) {
        // Go cyan tile with motion lines + GO wordmark.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x00, 0xAD, 0xD8));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        p.setPen(QPen(QColor(255, 255, 255, 200), 2.8, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(10, 26), QPointF(18, 26));
        p.drawLine(QPointF(7, 32), QPointF(15, 32));
        p.drawLine(QPointF(11, 38), QPointF(17, 38));
        QFont f;
        f.setBold(true);
        f.setItalic(true);
        f.setPixelSize(26);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(14, 12, 46, 40), Qt::AlignCenter, QStringLiteral("GO"));
    } else if (key == QStringLiteral("cpp")) {
        // Classic C++ ISO blue hexagon.
        QPolygonF hex;
        hex << QPointF(32, 4) << QPointF(57, 18) << QPointF(57, 46)
            << QPointF(32, 60) << QPointF(7, 46) << QPointF(7, 18);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x00, 0x59, 0x9C));
        p.drawPolygon(hex);
        QPolygonF inner;
        inner << QPointF(32, 4) << QPointF(57, 18) << QPointF(57, 46) << QPointF(32, 32);
        p.setBrush(QColor(0x00, 0x44, 0x82));
        p.drawPolygon(inner);
        QFont f;
        f.setBold(true);
        f.setPixelSize(28);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(10, 14, 30, 36), Qt::AlignCenter, QStringLiteral("C"));
        p.setPen(QPen(Qt::white, 2.8, Qt::SolidLine, Qt::RoundCap));
        // ++
        p.drawLine(QPointF(40, 27), QPointF(40, 37));
        p.drawLine(QPointF(35, 32), QPointF(45, 32));
        p.drawLine(QPointF(51, 27), QPointF(51, 37));
        p.drawLine(QPointF(46, 32), QPointF(56, 32));
    } else if (key == QStringLiteral("javascript")) {
        // Official-style JS yellow square + bottom-right JS.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xF7, 0xDF, 0x1E));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 10, 10);
        QFont f;
        f.setBold(true);
        f.setPixelSize(29);
        p.setFont(f);
        p.setPen(QColor(0x1E, 0x1E, 0x1E));
        p.drawText(QRectF(10, 24, 48, 34), Qt::AlignRight | Qt::AlignBottom, QStringLiteral("JS"));
    } else if (key == QStringLiteral("typescript")) {
        // Official-style TS blue square + white bottom-right TS.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x31, 0x78, 0xC6));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 10, 10);
        QFont f;
        f.setBold(true);
        f.setPixelSize(29);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(10, 24, 48, 34), Qt::AlignRight | Qt::AlignBottom, QStringLiteral("TS"));
    } else if (key == QStringLiteral("react")) {
        // React atom orbits.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x20, 0x23, 0x2A));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        p.translate(32, 32);
        const QColor cyan(0x61, 0xDA, 0xFB);
        p.setPen(QPen(cyan, 2.8));
        p.setBrush(Qt::NoBrush);
        for (qreal angle : {0.0, 60.0, -60.0}) {
            p.save();
            p.rotate(angle);
            p.drawEllipse(QPointF(0, 0), 21, 8.2);
            p.restore();
        }
        p.setPen(Qt::NoPen);
        p.setBrush(cyan);
        p.drawEllipse(QPointF(0, 0), 4.8, 4.8);
    } else if (key == QStringLiteral("angular")) {
        // Angular crimson shield + crisp A.
        QPolygonF leftHalf, rightHalf;
        leftHalf << QPointF(32, 5) << QPointF(8, 14) << QPointF(12, 46) << QPointF(32, 59);
        rightHalf << QPointF(32, 5) << QPointF(56, 14) << QPointF(52, 46) << QPointF(32, 59);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xDD, 0x00, 0x31));
        p.drawPolygon(leftHalf);
        p.setBrush(QColor(0xC3, 0x00, 0x2F));
        p.drawPolygon(rightHalf);
        QPainterPath a;
        a.moveTo(32, 16);
        a.lineTo(19, 45);
        a.lineTo(24.5, 45);
        a.lineTo(27.5, 38);
        a.lineTo(36.5, 38);
        a.lineTo(39.5, 45);
        a.lineTo(45, 45);
        a.closeSubpath();
        QPainterPath hole;
        hole.moveTo(32, 24);
        hole.lineTo(29, 33);
        hole.lineTo(35, 33);
        hole.closeSubpath();
        p.setBrush(Qt::white);
        p.drawPath(a.subtracted(hole));
    } else if (key == QStringLiteral("django")) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x09, 0x2E, 0x20));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        QFont f;
        f.setBold(true);
        f.setPixelSize(31);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(2, 2, 60, 58), Qt::AlignCenter, QStringLiteral("dj"));
    } else if (key == QStringLiteral("java")) {
        // Java cup + steam curves.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x1E, 0x29, 0x3B));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        // Steam
        p.setPen(QPen(QColor(0xF8, 0x98, 0x20), 2.8, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        QPainterPath s1, s2;
        s1.moveTo(26, 26); s1.cubicTo(20, 20, 32, 16, 26, 10);
        s2.moveTo(35, 26); s2.cubicTo(29, 20, 41, 16, 35, 10);
        p.drawPath(s1);
        p.drawPath(s2);
        // Cup body
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x53, 0x82, 0xA1));
        p.drawRoundedRect(QRectF(16, 30, 27, 17), 5, 5);
        p.setPen(QPen(QColor(0x53, 0x82, 0xA1), 3.0));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(36, 32, 13, 12), -90 * 16, 180 * 16);
        // Saucer
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xF8, 0x98, 0x20));
        p.drawRoundedRect(QRectF(13, 50, 38, 4), 2, 2);
    } else if (key == QStringLiteral("html-css")) {
        // Split HTML5 orange / CSS3 blue shield.
        QPolygonF left, right;
        left << QPointF(32, 6) << QPointF(10, 10) << QPointF(14, 50) << QPointF(32, 58);
        right << QPointF(32, 6) << QPointF(54, 10) << QPointF(50, 50) << QPointF(32, 58);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xE3, 0x4F, 0x26));
        p.drawPolygon(left);
        p.setBrush(QColor(0x15, 0x72, 0xB6));
        p.drawPolygon(right);
        QFont f;
        f.setBold(true);
        f.setPixelSize(21);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(6, 14, 52, 34), Qt::AlignCenter, QStringLiteral("</>"));
    } else if (key == QStringLiteral("dockerfile")) {
        // Docker blue whale + stacked containers.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x0B, 0x62, 0xA4));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        p.setBrush(QColor(0x52, 0xB9, 0xF8));
        // Stacked shipping containers
        const QList<QRectF> boxes = {
            {15, 22, 8, 7}, {25, 22, 8, 7}, {35, 22, 8, 7},
            {25, 13, 8, 7}, {35, 13, 8, 7},
        };
        for (const QRectF &bx : boxes) p.drawRoundedRect(bx, 1.5, 1.5);
        // Whale body
        QPainterPath whale;
        whale.moveTo(10, 32);
        whale.lineTo(48, 32);
        whale.quadTo(53, 27, 56, 28);
        whale.quadTo(54, 34, 49, 36);
        whale.quadTo(47, 50, 27, 50);
        whale.quadTo(11, 50, 10, 32);
        p.setBrush(Qt::white);
        p.drawPath(whale);
    } else if (key == QStringLiteral("shell")) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x1E, 0x24, 0x2B));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        p.setPen(QPen(QColor(0x4E, 0xAA, 0x25), 5.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        QPainterPath prompt;
        prompt.moveTo(16, 21);
        prompt.lineTo(29, 32);
        prompt.lineTo(16, 43);
        p.drawPath(prompt);
        p.setPen(QPen(Qt::white, 4.5, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(33, 43), QPointF(48, 43));
    } else if (key == QStringLiteral("sql")) {
        // Teal database cylinder stack.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x00, 0x5B, 0x73));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        const QColor light(0x4D, 0xD0, 0xE1);
        p.setBrush(QColor(0x00, 0x97, 0xA7));
        p.drawRoundedRect(QRectF(14, 18, 36, 30), 6, 6);
        p.setPen(QPen(light, 2.2));
        p.setBrush(QColor(0x00, 0x83, 0x8F));
        p.drawEllipse(QRectF(14, 13, 36, 12));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(14, 24, 36, 12), 180 * 16, 180 * 16);
        p.drawArc(QRectF(14, 34, 36, 12), 180 * 16, 180 * 16);
    } else if (key == QStringLiteral("json")) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x2D, 0x33, 0x3B));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        QFont f;
        f.setBold(true);
        f.setPixelSize(30);
        p.setFont(f);
        p.setPen(QColor(0xF0, 0xC6, 0x74));
        p.drawText(QRectF(2, 0, 60, 60), Qt::AlignCenter, QStringLiteral("{ }"));
    } else if (key == QStringLiteral("markdown")) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x1F, 0x6F, 0xEB));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 12, 12);
        p.setPen(QPen(Qt::white, 2.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(10, 17, 44, 30), 4, 4);
        QFont f;
        f.setBold(true);
        f.setPixelSize(19);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(12, 17, 26, 30), Qt::AlignCenter, QStringLiteral("M"));
        p.setPen(QPen(Qt::white, 2.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(42, 24), QPointF(42, 38));
        p.drawLine(QPointF(37, 33), QPointF(42, 39));
        p.drawLine(QPointF(47, 33), QPointF(42, 39));
    } else if (key == QStringLiteral("cmake")) {
        // CMake iconic blue/red/green triangle triad.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x1B, 0x22, 0x30));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        QPolygonF t1, t2, t3;
        t1 << QPointF(32, 10) << QPointF(10, 52) << QPointF(34, 34);
        t2 << QPointF(32, 10) << QPointF(54, 52) << QPointF(34, 34);
        t3 << QPointF(10, 52) << QPointF(54, 52) << QPointF(34, 38);
        p.setBrush(QColor(0x06, 0x4F, 0x8C));
        p.drawPolygon(t1);
        p.setBrush(QColor(0xD3, 0x2F, 0x2F));
        p.drawPolygon(t2);
        p.setBrush(QColor(0x3F, 0xAE, 0x49));
        p.drawPolygon(t3);
    } else if (key == QStringLiteral("ruby")) {
        // Faceted crimson Ruby gem.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x2D, 0x16, 0x19));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        QPolygonF gem, top, left;
        gem << QPointF(19, 14) << QPointF(45, 14) << QPointF(54, 27)
            << QPointF(32, 52) << QPointF(10, 27);
        top << QPointF(19, 14) << QPointF(45, 14) << QPointF(32, 27);
        left << QPointF(19, 14) << QPointF(10, 27) << QPointF(32, 52) << QPointF(32, 27);
        p.setBrush(QColor(0xCC, 0x34, 0x2D));
        p.drawPolygon(gem);
        p.setBrush(QColor(0xEF, 0x53, 0x50));
        p.drawPolygon(top);
        p.setBrush(QColor(0xA6, 0x1C, 0x17));
        p.drawPolygon(left);
    } else if (key == QStringLiteral("php")) {
        // Classic PHP indigo oval.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x77, 0x7B, 0xB4));
        p.drawEllipse(QRectF(3, 14, 58, 36));
        p.setPen(QPen(QColor(255, 255, 255, 180), 1.8));
        p.drawEllipse(QRectF(6, 17, 52, 30));
        QFont f;
        f.setBold(true);
        f.setItalic(true);
        f.setPixelSize(21);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(4, 14, 56, 36), Qt::AlignCenter, QStringLiteral("php"));
    } else if (key == QStringLiteral("yaml")) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xCB, 0x17, 0x1E));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        QFont f;
        f.setBold(true);
        f.setPixelSize(20);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(2, 10, 60, 44), Qt::AlignCenter, QStringLiteral("YAML"));
    } else if (key == QStringLiteral("toml")) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x9C, 0x42, 0x21));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        QFont f;
        f.setBold(true);
        f.setPixelSize(26);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(2, 2, 60, 58), Qt::AlignCenter, QStringLiteral("[T]"));
    } else if (key == QStringLiteral("xml")) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xF9, 0x73, 0x16));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        QFont f;
        f.setBold(true);
        f.setPixelSize(22);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(2, 2, 60, 58), Qt::AlignCenter, QStringLiteral("XML"));
    } else {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x47, 0x55, 0x69));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 14, 14);
        QFont f;
        f.setBold(true);
        f.setPixelSize(22);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(2, 2, 60, 58), Qt::AlignCenter, name.left(2).toUpper());
    }
    p.restore();
}

enum ExtensionItemRole {
    TitleRole = Qt::UserRole + 10,
    VersionRole,
    DescriptionRole,
    MetaRole,
    PublisherRole,
    VerifiedRole,
    StatusRole,
    StatusKindRole,
};

class ExtensionItemDelegate : public QStyledItemDelegate {
public:
    explicit ExtensionItemDelegate(bool installedList, QObject *parent = nullptr)
        : QStyledItemDelegate(parent), m_installed(installedList) {}

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return QSize(0, m_installed ? 58 : 68);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        const ThemeManager &theme = ThemeManager::instance();
        const QRect row = option.rect.adjusted(3, 2, -3, -2);
        if (option.state & QStyle::State_Selected) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(theme.color(ThemeKeys::treeSelected));
            painter->drawRoundedRect(row, 6, 6);
        } else if (option.state & QStyle::State_MouseOver) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(theme.color(ThemeKeys::treeHover));
            painter->drawRoundedRect(row, 6, 6);
        }

        const QColor textColor = theme.color(ThemeKeys::text);
        const QColor secondary = theme.color(ThemeKeys::secondaryText);
        const QColor muted = theme.color(ThemeKeys::disabledText);
        const QColor accent = theme.color(ThemeKeys::accent);
        const QColor accentFg = theme.color(ThemeKeys::accentForeground);

        const int iconSize = m_installed ? 34 : 38;
        const QRect iconRect(row.left() + 8, row.top() + (row.height() - iconSize) / 2,
                             iconSize, iconSize);
        const QIcon icon = index.data(Qt::DecorationRole).value<QIcon>();
        if (!icon.isNull()) icon.paint(painter, iconRect);

        const int textLeft = iconRect.right() + 10;
        const int textRight = row.right() - 10;
        const QRect textRect(textLeft, row.top() + 6, qMax(20, textRight - textLeft),
                             row.height() - 12);

        QFont titleFont = option.font;
        titleFont.setPixelSize(13);
        titleFont.setBold(true);
        QFont smallFont = option.font;
        smallFont.setPixelSize(11);
        QFont metaFont = option.font;
        metaFont.setPixelSize(10.5);

        const QString title = index.data(TitleRole).toString();
        const QString description = index.data(DescriptionRole).toString();
        const QString publisher = index.data(PublisherRole).toString();
        const bool verified = index.data(VerifiedRole).toBool();
        const QString status = index.data(StatusRole).toString();
        const int statusKind = index.data(StatusKindRole).toInt();

        painter->setFont(titleFont);
        painter->setPen(textColor);
        painter->drawText(QRect(textRect.left(), textRect.top(), textRect.width(), 17),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          QFontMetrics(titleFont).elidedText(title, Qt::ElideRight, textRect.width()));

        painter->setFont(smallFont);
        painter->setPen(secondary);
        const QRect descRect(textRect.left(), textRect.top() + 18, textRect.width(), 16);
        painter->drawText(descRect, Qt::AlignLeft | Qt::AlignVCenter,
                          QFontMetrics(smallFont).elidedText(description, Qt::ElideRight, descRect.width()));

        int rightLimit = textRight;
        if (!status.isEmpty()) {
            QFont pillFont = option.font;
            pillFont.setPixelSize(9);
            pillFont.setBold(true);
            const QFontMetrics pillMetrics(pillFont);
            const int pillWidth = qMin(76, pillMetrics.horizontalAdvance(status) + 12);
            const QRect pillRect(textRight - pillWidth, textRect.top() + 36, pillWidth, 16);
            painter->setPen(Qt::NoPen);
            painter->setBrush(statusKind == 1 ? accent : theme.color(ThemeKeys::buttonBackground));
            painter->drawRoundedRect(pillRect, 8, 8);
            painter->setFont(pillFont);
            painter->setPen(statusKind == 1 ? accentFg : secondary);
            painter->drawText(pillRect, Qt::AlignCenter,
                              pillMetrics.elidedText(status, Qt::ElideRight, pillWidth - 6));
            rightLimit = pillRect.left() - 6;
        }

        // Bottom row: Publisher + blue verified checkmark tick.
        const int metaY = textRect.top() + 36;
        painter->setFont(metaFont);
        painter->setPen(muted);
        const QString pubLabel = publisher.isEmpty() ? QString::fromLatin1(kPublisherName) : publisher;
        const int pubMaxW = qMax(20, rightLimit - textRect.left() - (verified ? 16 : 0));
        const QString elidedPub = QFontMetrics(metaFont).elidedText(pubLabel, Qt::ElideRight, pubMaxW);
        const int pubW = QFontMetrics(metaFont).horizontalAdvance(elidedPub);
        painter->drawText(QRect(textRect.left(), metaY, pubW + 2, 16),
                          Qt::AlignLeft | Qt::AlignVCenter, elidedPub);
        if (verified && (textRect.left() + pubW + 16 <= rightLimit)) {
            paintVerifiedBadge(*painter, QRectF(textRect.left() + pubW + 4, metaY + 2, 12, 12));
        }

        painter->restore();
    }

private:
    bool m_installed = false;
};

} // namespace

QIcon extensionLogoIcon(const QString &id, const QString &name, int size)
{
    const qreal dpr = 2.0;
    QPixmap pm(int(size * dpr), int(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    drawVectorLogo(p, QRectF(0, 0, size, size), id, name);
    return QIcon(pm);
}

// ===========================================================================
// ExtensionDetailPage (VS Code-style tab in editor space)
// ===========================================================================
ExtensionDetailPage::ExtensionDetailPage(ZedExtensionHost *host, const QString &extensionId,
                                         QWidget *parent)
    : QWidget(parent), m_host(host), m_id(extensionId)
{
    setObjectName(QStringLiteral("extensionDetailPage"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    root->addWidget(scroll, 1);

    m_bodyScrollContent = new QWidget(scroll);
    m_bodyScrollContent->setObjectName(QStringLiteral("extensionDetailContent"));
    auto *pageLayout = new QVBoxLayout(m_bodyScrollContent);
    pageLayout->setContentsMargins(36, 28, 36, 32);
    pageLayout->setSpacing(18);

    // ---- Hero header (logo + title + LazyCode ✓ + Install/Manage buttons) ----
    auto *hero = new QHBoxLayout;
    hero->setSpacing(22);

    m_logo = new QLabel(m_bodyScrollContent);
    m_logo->setFixedSize(88, 88);
    m_logo->setAlignment(Qt::AlignCenter);
    hero->addWidget(m_logo, 0, Qt::AlignTop);

    auto *infoCol = new QVBoxLayout;
    infoCol->setSpacing(6);

    auto *titleRow = new QHBoxLayout;
    titleRow->setSpacing(10);
    m_title = new QLabel(m_bodyScrollContent);
    m_title->setObjectName(QStringLiteral("extDetailTitle"));
    m_title->setFont(lazycoder::uiFont(22, QFont::Bold));
    m_version = new QLabel(m_bodyScrollContent);
    m_version->setFont(lazycoder::uiFont(11, QFont::Medium));
    m_statusPill = new QLabel(m_bodyScrollContent);
    m_statusPill->setFont(lazycoder::uiFont(10, QFont::DemiBold));
    m_statusPill->hide();
    titleRow->addWidget(m_title);
    titleRow->addWidget(m_version, 0, Qt::AlignVCenter);
    titleRow->addWidget(m_statusPill, 0, Qt::AlignVCenter);
    titleRow->addStretch(1);
    infoCol->addLayout(titleRow);

    auto *pubRow = new QHBoxLayout;
    pubRow->setSpacing(5);
    m_publisher = new QLabel(m_bodyScrollContent);
    m_publisher->setFont(lazycoder::uiFont(12, QFont::Medium));
    m_verifiedTick = new QLabel(m_bodyScrollContent);
    m_verifiedTick->setPixmap(verifiedTickPixmap(15));
    m_verifiedTick->setFixedSize(15, 15);
    m_verifiedTick->setToolTip(QStringLiteral("Verified publisher: LazyCode"));
    pubRow->addWidget(m_publisher);
    pubRow->addWidget(m_verifiedTick, 0, Qt::AlignVCenter);
    pubRow->addStretch(1);
    infoCol->addLayout(pubRow);

    m_desc = new QLabel(m_bodyScrollContent);
    m_desc->setFont(lazycoder::uiFont(12.5));
    m_desc->setWordWrap(true);
    infoCol->addWidget(m_desc);

    auto *actionRow = new QHBoxLayout;
    actionRow->setSpacing(8);
    actionRow->setContentsMargins(0, 6, 0, 0);
    m_primaryBtn = new QPushButton(QStringLiteral("Install"), m_bodyScrollContent);
    m_primaryBtn->setObjectName(QStringLiteral("extDetailInstallButton"));
    m_primaryBtn->setCursor(Qt::PointingHandCursor);
    m_primaryBtn->setMinimumHeight(30);
    m_primaryBtn->setMinimumWidth(96);
    m_secondaryBtn = new QPushButton(QStringLiteral("Uninstall"), m_bodyScrollContent);
    m_secondaryBtn->setObjectName(QStringLiteral("extDetailUninstallButton"));
    m_secondaryBtn->setCursor(Qt::PointingHandCursor);
    m_secondaryBtn->setMinimumHeight(30);
    m_secondaryBtn->hide();
    actionRow->addWidget(m_primaryBtn);
    actionRow->addWidget(m_secondaryBtn);
    actionRow->addStretch(1);
    infoCol->addLayout(actionRow);

    m_progress = new QProgressBar(m_bodyScrollContent);
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setFixedHeight(6);
    m_progress->setTextVisible(false);
    m_progress->setMaximumWidth(280);
    m_progress->hide();
    m_progressText = new QLabel(m_bodyScrollContent);
    m_progressText->setFont(lazycoder::uiFont(10.5));
    m_progressText->hide();
    infoCol->addWidget(m_progress);
    infoCol->addWidget(m_progressText);

    hero->addLayout(infoCol, 1);
    pageLayout->addLayout(hero);

    m_divider = new QWidget(m_bodyScrollContent);
    m_divider->setFixedHeight(1);
    pageLayout->addWidget(m_divider);

    // ---- Two-column VS Code Details body ----
    auto *bodyRow = new QHBoxLayout;
    bodyRow->setSpacing(28);

    m_overview = new QLabel(m_bodyScrollContent);
    m_overview->setObjectName(QStringLiteral("extDetailOverview"));
    m_overview->setWordWrap(true);
    m_overview->setTextFormat(Qt::RichText);
    m_overview->setOpenExternalLinks(true);
    m_overview->setTextInteractionFlags(Qt::TextBrowserInteraction);
    m_overview->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    bodyRow->addWidget(m_overview, 3);

    m_metaCard = new QWidget(m_bodyScrollContent);
    m_metaCard->setObjectName(QStringLiteral("extDetailMetaCard"));
    m_metaCard->setFixedWidth(240);
    auto *metaLayout = new QVBoxLayout(m_metaCard);
    metaLayout->setContentsMargins(16, 14, 16, 14);
    metaLayout->setSpacing(6);
    m_meta = new QLabel(m_metaCard);
    m_meta->setWordWrap(true);
    m_meta->setTextFormat(Qt::RichText);
    m_meta->setOpenExternalLinks(true);
    m_meta->setTextInteractionFlags(Qt::TextBrowserInteraction);
    m_meta->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    metaLayout->addWidget(m_meta);
    metaLayout->addStretch(1);
    bodyRow->addWidget(m_metaCard, 0, Qt::AlignTop);

    pageLayout->addLayout(bodyRow, 1);
    scroll->setWidget(m_bodyScrollContent);

    connect(m_primaryBtn, &QPushButton::clicked, this, [this] {
        if (!m_host || m_id.isEmpty()) return;
        if (m_host->isInstalled(m_id)) {
            m_host->setEnabled(m_id, !m_host->isEnabled(m_id));
            refresh();
        } else if (m_installingId.isEmpty()) {
            m_installingId = m_id;
            setProgress(0, QStringLiteral("Starting download…"));
            m_host->installFromCatalog(m_id);
        }
    });
    connect(m_secondaryBtn, &QPushButton::clicked, this, [this] {
        if (!m_host || !m_host->isInstalled(m_id)) return;
        const auto answer = QMessageBox::question(
            this, QStringLiteral("Uninstall extension"),
            QStringLiteral("Remove \"%1\" from %2?").arg(m_id, m_host->extensionsDir()));
        if (answer != QMessageBox::Yes) return;
        if (m_host->uninstall(m_id)) refresh();
    });

    if (m_host) {
        connect(m_host, &ZedExtensionHost::installed, this, [this](const QString &id) {
            if (id == m_id) {
                m_installingId.clear();
                setProgress(100, QStringLiteral("Installed"));
                refresh();
            }
        });
        connect(m_host, &ZedExtensionHost::uninstalled, this, [this](const QString &id) {
            if (id == m_id) refresh();
        });
        connect(m_host, &ZedExtensionHost::installProgress, this,
                [this](const QString &id, int percent, const QString &stage) {
                    if (id == m_id) setProgress(percent, stage);
                });
        connect(m_host, &ZedExtensionHost::installFinished, this,
                [this](const QString &id, bool success, const QString &error) {
                    if (id != m_id) return;
                    m_installingId.clear();
                    if (success) setProgress(100, QStringLiteral("Installed"));
                    else setProgress(0, error.isEmpty() ? QStringLiteral("Install failed") : error, true);
                    refresh();
                });
    }

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](const QString &) { applyTheme(); refresh(); });

    applyTheme();
    refresh();
}

void ExtensionDetailPage::applyTheme()
{
    const ThemeManager &tm = ThemeManager::instance();
    const QString bg = tm.cssColor(ThemeKeys::editorBackground);
    const QString fg = tm.cssColor(ThemeKeys::text);
    const QString sec = tm.cssColor(ThemeKeys::secondaryText);
    const QString muted = tm.cssColor(ThemeKeys::disabledText);
    const QString accent = tm.cssColor(ThemeKeys::accent);
    const QString accentFg = tm.cssColor(ThemeKeys::accentForeground);
    const QString div = tm.cssColor(ThemeKeys::divider);
    const QString sideBg = tm.cssColor(ThemeKeys::sidebarBackground);

    setStyleSheet(QStringLiteral("QScrollArea, QWidget#extensionDetailContent { background:%1; border:none; }")
                      .arg(bg));
    m_title->setStyleSheet(QStringLiteral("color:%1; background:transparent;").arg(fg));
    m_version->setStyleSheet(QStringLiteral(
        "color:%1; background:%2; border-radius:4px; padding:2px 6px;").arg(sec, sideBg));
    m_publisher->setStyleSheet(QStringLiteral("color:%1; background:transparent;").arg(sec));
    m_desc->setStyleSheet(QStringLiteral("color:%1; background:transparent;").arg(fg));
    m_divider->setStyleSheet(QStringLiteral("background:%1;").arg(div));
    m_metaCard->setStyleSheet(QStringLiteral(
        "QWidget#extDetailMetaCard { background:%1; border:1px solid %2; border-radius:8px; }")
        .arg(sideBg, div));
    m_primaryBtn->setStyleSheet(QStringLiteral(
        "QPushButton { background:%1; color:%2; border:none; border-radius:5px;"
        "  padding:5px 16px; font-weight:600; font-size:12px; }"
        "QPushButton:hover:enabled { opacity:0.92; }"
        "QPushButton:disabled { background:%3; color:%4; }")
        .arg(accent, accentFg, sideBg, muted));
    m_secondaryBtn->setStyleSheet(QStringLiteral(
        "QPushButton { background:transparent; color:%1; border:1px solid %2; border-radius:5px;"
        "  padding:5px 14px; font-size:12px; }"
        "QPushButton:hover { background:%3; }")
        .arg(fg, div, tm.cssColor(ThemeKeys::treeHover)));
    m_progress->setStyleSheet(QStringLiteral(
        "QProgressBar { background:%1; border:none; border-radius:3px; }"
        "QProgressBar::chunk { background:%2; border-radius:3px; }")
        .arg(sideBg, accent));
}

void ExtensionDetailPage::setProgress(int percent, const QString &stage, bool error)
{
    const ThemeManager &tm = ThemeManager::instance();
    const int clamped = qBound(0, percent, 100);
    m_progress->setValue(clamped);
    m_progress->setVisible(!error && clamped < 100);
    m_progressText->setText(error ? stage : (clamped >= 100 ? QStringLiteral("Installed successfully.") : QStringLiteral("%1 (%2%)").arg(stage).arg(clamped)));
    m_progressText->setStyleSheet(QStringLiteral("color:%1; background:transparent;")
                                      .arg(error ? tm.cssColor(ThemeKeys::error) : tm.cssColor(ThemeKeys::secondaryText)));
    m_progressText->show();
}

void ExtensionDetailPage::refresh()
{
    if (!m_host) return;
    const ExtensionCatalogEntry *cat = m_host->catalogEntry(m_id);
    const ZedExtension *inst = m_host->extension(m_id);
    if (!cat && !inst) return;

    const ThemeManager &tm = ThemeManager::instance();
    auto esc = [](const QString &s) { return s.toHtmlEscaped(); };

    const QString name = cat ? cat->name : inst->name;
    const QString version = cat ? cat->version : inst->version;
    const QString desc = cat ? cat->description : inst->description;
    const bool isInstalled = (inst != nullptr);
    const bool isEnabled = isInstalled && inst->enabled;

    m_logo->setPixmap(extensionLogoIcon(m_id, name, 84).pixmap(84, 84));
    m_title->setText(name);
    m_version->setText(QStringLiteral("v%1").arg(version));
    m_publisher->setText(QStringLiteral("Published by %1").arg(QString::fromLatin1(kPublisherName)));
    m_desc->setText(desc);

    if (isInstalled) {
        m_statusPill->setText(isEnabled ? QStringLiteral("Installed") : QStringLiteral("Disabled"));
        m_statusPill->setStyleSheet(QStringLiteral(
            "color:%1; background:%2; border-radius:4px; padding:2px 7px;")
            .arg(isEnabled ? tm.cssColor(ThemeKeys::gitAdded) : tm.cssColor(ThemeKeys::warning),
                 tm.cssColor(ThemeKeys::sidebarBackground)));
        m_statusPill->show();
        m_primaryBtn->setText(isEnabled ? QStringLiteral("Disable") : QStringLiteral("Enable"));
        m_primaryBtn->setEnabled(true);
        m_secondaryBtn->show();
    } else if (m_installingId == m_id) {
        m_statusPill->hide();
        m_primaryBtn->setText(QStringLiteral("Installing…"));
        m_primaryBtn->setEnabled(false);
        m_secondaryBtn->hide();
    } else {
        m_statusPill->hide();
        m_primaryBtn->setText(QStringLiteral("Install"));
        m_primaryBtn->setEnabled(!cat || !cat->downloadUrl.isEmpty());
        m_secondaryBtn->hide();
    }

    const QString fg = tm.cssColor(ThemeKeys::text);
    const QString sec = tm.cssColor(ThemeKeys::secondaryText);
    const QString accent = tm.cssColor(ThemeKeys::accent);

    QString html;
    html += QStringLiteral("<div style='color:%1; font-size:13px; line-height:1.55'>").arg(fg);
    html += QStringLiteral("<h3 style='margin:0 0 8px 0; font-size:16px'>Overview</h3>");
    if (!desc.isEmpty()) html += QStringLiteral("<p style='margin:0 0 14px 0; color:%1'>%2</p>").arg(sec, esc(desc));

    const QStringList features = cat && !cat->features.isEmpty() ? cat->features
                               : (inst ? inst->features : QStringList());
    if (!features.isEmpty()) {
        html += QStringLiteral("<h4 style='margin:14px 0 6px 0; font-size:13px'>Features</h4><ul style='margin:0 0 14px 18px'>");
        for (const QString &f : features)
            html += QStringLiteral("<li style='margin:3px 0'>%1</li>").arg(esc(f));
        html += QStringLiteral("</ul>");
    }

    const QStringList langs = cat && !cat->languages.isEmpty() ? cat->languages
                            : (inst ? inst->languagePaths : QStringList());
    if (!langs.isEmpty())
        html += QStringLiteral("<p style='margin:8px 0'><b>Languages:</b> <span style='color:%1'>%2</span></p>")
                    .arg(sec, esc(langs.join(QStringLiteral(", "))));
    if (inst && !inst->snippetPaths.isEmpty())
        html += QStringLiteral("<p style='margin:8px 0'><b>Snippets:</b> <span style='color:%1'>%2</span></p>")
                    .arg(sec, esc(inst->snippetPaths.join(QStringLiteral(", "))));
    if (inst && !inst->languageServerNames.isEmpty())
        html += QStringLiteral("<p style='margin:8px 0'><b>Language servers:</b> <span style='color:%1'>%2</span></p>")
                    .arg(sec, esc(inst->languageServerNames.join(QStringLiteral(", "))));
    if (inst && !inst->themePaths.isEmpty())
        html += QStringLiteral("<p style='margin:8px 0'><b>Themes:</b> <span style='color:%1'>%2</span></p>")
                    .arg(sec, esc(inst->themePaths.join(QStringLiteral(", "))));
    if (inst && !inst->repository.isEmpty())
        html += QStringLiteral("<p style='margin:12px 0'><b>Repository:</b> <a style='color:%1' href='%2'>%2</a></p>")
                    .arg(accent, esc(inst->repository));
    html += QStringLiteral("</div>");
    m_overview->setText(html);

    // Right sidebar metadata card (VS Code More Info style).
    QString metaHtml;
    metaHtml += QStringLiteral("<div style='color:%1; font-size:11.5px; line-height:1.5'>").arg(fg);
    metaHtml += QStringLiteral("<div style='font-weight:700; font-size:11px; letter-spacing:0.6px; color:%1; margin-bottom:8px'>MORE INFO</div>").arg(sec);
    auto row = [&](const QString &k, const QString &v) {
        metaHtml += QStringLiteral("<div style='margin-bottom:7px'><div style='color:%1; font-size:10.5px'>%2</div><div>%3</div></div>")
                        .arg(sec, k, v);
    };
    row(QStringLiteral("Identifier"), esc(m_id));
    row(QStringLiteral("Version"), esc(version));
    row(QStringLiteral("Publisher"), QStringLiteral("%1 <span style='color:#2F81F7; font-weight:700'>✓</span>").arg(QString::fromLatin1(kPublisherName)));
    if (cat && !cat->categories.isEmpty())
        row(QStringLiteral("Categories"), esc(cat->categories.join(QStringLiteral(", "))));
    if (cat && !cat->tags.isEmpty())
        row(QStringLiteral("Tags"), esc(cat->tags.join(QStringLiteral(", "))));
    if (cat && cat->size > 0)
        row(QStringLiteral("Package Size"), esc(formatBytes(cat->size)));
    if (inst) {
        row(QStringLiteral("Runtime"), inst->component ? QStringLiteral("Component-model WASM") : QStringLiteral("Core WASM"));
        row(QStringLiteral("Location"), QStringLiteral("<span style='color:%1; font-size:10px'>%2</span>").arg(sec, esc(inst->path)));
    }
    if (cat && !cat->downloadUrl.isEmpty()) {
        metaHtml += QStringLiteral("<div style='margin-top:10px'><a style='color:%1' href='%2'>Open GitHub Release ↗</a></div>")
                        .arg(accent, esc(cat->downloadUrl));
    }
    metaHtml += QStringLiteral("</div>");
    m_meta->setText(metaHtml);
}

// ===========================================================================
// ZedExtensionsPanel (sidebar)
// ===========================================================================
ZedExtensionsPanel::ZedExtensionsPanel(ZedExtensionHost *host, QWidget *parent)
    : QWidget(parent), m_host(host)
{
    setObjectName(QStringLiteral("zedExtensionsPanel"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 6, 10, 10);
    layout->setSpacing(8);

    m_tabs = new QTabBar(this);
    m_tabs->setObjectName(QStringLiteral("zedExtensionsTabs"));
    m_tabs->setDrawBase(false);
    m_tabs->setExpanding(true);
    m_tabs->setUsesScrollButtons(false);
    m_tabs->setElideMode(Qt::ElideNone);
    m_tabs->setCursor(Qt::PointingHandCursor);
    m_tabs->addTab(QStringLiteral("Marketplace"));
    m_tabs->addTab(QStringLiteral("Installed"));
    layout->addWidget(m_tabs);

    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("zedExtensionsStack"));
    layout->addWidget(m_stack, 1);

    // ---- Marketplace page ------------------------------------------------
    auto *marketPage = new QWidget(m_stack);
    marketPage->setObjectName(QStringLiteral("zedMarketplacePage"));
    auto *marketLayout = new QVBoxLayout(marketPage);
    marketLayout->setContentsMargins(0, 0, 0, 0);
    marketLayout->setSpacing(8);

    m_search = new QLineEdit(marketPage);
    m_search->setObjectName(QStringLiteral("zedMarketplaceSearch"));
    m_search->setPlaceholderText(QStringLiteral("Search extensions in Marketplace"));
    m_search->setClearButtonEnabled(true);
    m_search->addAction(iconFor(QStringLiteral("search")), QLineEdit::LeadingPosition);
    m_search->setMinimumHeight(30);
    marketLayout->addWidget(m_search);

    auto *filterRow = new QHBoxLayout;
    filterRow->setSpacing(8);
    m_category = new QComboBox(marketPage);
    m_category->setObjectName(QStringLiteral("zedCategoryFilter"));
    m_category->addItems({QStringLiteral("All"), QStringLiteral("Languages"),
                          QStringLiteral("Frameworks"), QStringLiteral("Tools")});
    m_category->setMinimumWidth(110);
    m_category->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_category->setCursor(Qt::PointingHandCursor);
    filterRow->addWidget(m_category, 1);
    m_marketCount = new QLabel(marketPage);
    m_marketCount->setObjectName(QStringLiteral("zedMarketplaceCount"));
    m_marketCount->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    filterRow->addWidget(m_marketCount);
    marketLayout->addLayout(filterRow);

    m_marketSplit = new QSplitter(Qt::Vertical, marketPage);
    m_marketSplit->setObjectName(QStringLiteral("zedMarketplaceSplit"));
    m_marketSplit->setChildrenCollapsible(false);
    m_marketSplit->setHandleWidth(4);
    m_marketList = new QListWidget(m_marketSplit);
    m_marketList->setObjectName(QStringLiteral("zedMarketplaceList"));
    m_marketList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_marketList->setSpacing(0);
    m_marketList->setUniformItemSizes(true);
    m_marketList->setMouseTracking(true);
    m_marketList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_marketList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_marketList->setCursor(Qt::PointingHandCursor);
    if (m_marketList->viewport()) m_marketList->viewport()->setCursor(Qt::PointingHandCursor);
    m_marketList->setItemDelegate(new ExtensionItemDelegate(false, m_marketList));
    m_marketDetail = new QTextBrowser(m_marketSplit);
    m_marketDetail->setObjectName(QStringLiteral("zedMarketplaceDetail"));
    m_marketDetail->setOpenExternalLinks(true);
    m_marketDetail->setPlaceholderText(QStringLiteral("Select an extension to see its features and install it."));
    m_marketDetail->document()->setDefaultStyleSheet(QStringLiteral(
        "h3 { margin: 0 0 4px 0; font-size: 14px; }"
        "p { margin: 4px 0; } ul { margin: 4px 0 4px 14px; } li { margin: 2px 0; }"));
    m_marketSplit->addWidget(m_marketList);
    m_marketSplit->addWidget(m_marketDetail);
    m_marketSplit->setStretchFactor(0, 3);
    m_marketSplit->setStretchFactor(1, 2);
    m_marketSplit->setSizes({330, 170});
    marketLayout->addWidget(m_marketSplit, 1);

    m_marketStatus = new QLabel(marketPage);
    m_marketStatus->setObjectName(QStringLiteral("zedMarketplaceStatus"));
    m_marketStatus->setWordWrap(true);
    m_marketStatus->hide();
    marketLayout->addWidget(m_marketStatus);

    m_marketProgress = new QProgressBar(marketPage);
    m_marketProgress->setObjectName(QStringLiteral("zedMarketplaceProgress"));
    m_marketProgress->setRange(0, 100);
    m_marketProgress->setValue(0);
    m_marketProgress->setFormat(QStringLiteral("%p%"));
    m_marketProgress->setTextVisible(true);
    m_marketProgress->setFixedHeight(16);
    m_marketProgress->hide();
    marketLayout->addWidget(m_marketProgress);

    m_marketActionsWrap = new QWidget(marketPage);
    auto *marketActions = new QHBoxLayout(m_marketActionsWrap);
    marketActions->setContentsMargins(0, 0, 0, 0);
    marketActions->setSpacing(6);
    auto *marketHint = new QLabel(QStringLiteral("GitHub Releases"), m_marketActionsWrap);
    marketHint->setObjectName(QStringLiteral("ideMuted"));
    marketActions->addWidget(marketHint, 1);
    m_marketInstall = new QPushButton(QStringLiteral("Install"), m_marketActionsWrap);
    m_marketInstall->setObjectName(QStringLiteral("zedMarketplaceInstallButton"));
    m_marketInstall->setCursor(Qt::PointingHandCursor);
    m_marketInstall->setEnabled(false);
    m_marketInstall->setMinimumHeight(28);
    marketActions->addWidget(m_marketInstall);
    marketLayout->addWidget(m_marketActionsWrap);

    m_stack->addWidget(marketPage);

    // ---- Installed page --------------------------------------------------
    auto *installedPage = new QWidget(m_stack);
    installedPage->setObjectName(QStringLiteral("zedInstalledPage"));
    auto *installedLayout = new QVBoxLayout(installedPage);
    installedLayout->setContentsMargins(0, 0, 0, 0);
    installedLayout->setSpacing(8);

    auto *installRow = new QHBoxLayout;
    installRow->setSpacing(6);
    m_installFolder = new QPushButton(QStringLiteral("Folder…"), installedPage);
    m_installFolder->setObjectName(QStringLiteral("zedInstallFolderButton"));
    m_installFolder->setIcon(iconFor(QStringLiteral("folder")));
    m_installFolder->setToolTip(QStringLiteral("Install a folder containing extension.toml and extension.wasm"));
    m_installFolder->setCursor(Qt::PointingHandCursor);
    m_installFolder->setMinimumHeight(28);
    m_installWasm = new QPushButton(QStringLiteral(".wasm…"), installedPage);
    m_installWasm->setObjectName(QStringLiteral("zedInstallWasmButton"));
    m_installWasm->setIcon(iconFor(QStringLiteral("file")));
    m_installWasm->setToolTip(QStringLiteral("Install an extension.wasm binary with its extension.toml manifest"));
    m_installWasm->setCursor(Qt::PointingHandCursor);
    m_installWasm->setMinimumHeight(28);
    m_rescan = new QPushButton(installedPage);
    m_rescan->setObjectName(QStringLiteral("zedRescanButton"));
    m_rescan->setIcon(iconFor(QStringLiteral("refresh")));
    m_rescan->setToolTip(QStringLiteral("Rescan installed extensions"));
    m_rescan->setCursor(Qt::PointingHandCursor);
    m_rescan->setFixedSize(28, 28);
    installRow->addWidget(m_installFolder, 1);
    installRow->addWidget(m_installWasm, 1);
    installRow->addWidget(m_rescan);
    installedLayout->addLayout(installRow);

    m_status = new QLabel(installedPage);
    m_status->setObjectName(QStringLiteral("zedExtensionsStatus"));
    m_status->setWordWrap(true);
    m_status->hide();
    installedLayout->addWidget(m_status);

    m_errors = new QLabel(installedPage);
    m_errors->setObjectName(QStringLiteral("zedExtensionsErrors"));
    m_errors->setWordWrap(true);
    m_errors->hide();
    installedLayout->addWidget(m_errors);

    m_installedSplit = new QSplitter(Qt::Vertical, installedPage);
    m_installedSplit->setChildrenCollapsible(false);
    m_installedSplit->setHandleWidth(4);
    m_list = new QListWidget(m_installedSplit);
    m_list->setObjectName(QStringLiteral("zedExtensionsList"));
    m_list->setAlternatingRowColors(false);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setSpacing(0);
    m_list->setUniformItemSizes(true);
    m_list->setMouseTracking(true);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setCursor(Qt::PointingHandCursor);
    if (m_list->viewport()) m_list->viewport()->setCursor(Qt::PointingHandCursor);
    m_list->setItemDelegate(new ExtensionItemDelegate(true, m_list));
    m_detail = new QTextBrowser(m_installedSplit);
    m_detail->setObjectName(QStringLiteral("zedExtensionDetail"));
    m_detail->setOpenExternalLinks(true);
    m_detail->setPlaceholderText(QStringLiteral("Select an installed extension to inspect its manifest and binary."));
    m_detail->document()->setDefaultStyleSheet(QStringLiteral(
        "h3 { margin: 0 0 4px 0; font-size: 14px; }"
        "p { margin: 4px 0; } ul { margin: 4px 0 4px 14px; } li { margin: 2px 0; }"));
    m_installedSplit->addWidget(m_list);
    m_installedSplit->addWidget(m_detail);
    m_installedSplit->setStretchFactor(0, 2);
    m_installedSplit->setStretchFactor(1, 3);
    m_installedSplit->setSizes({220, 180});
    installedLayout->addWidget(m_installedSplit, 1);

    m_installedActionsWrap = new QWidget(installedPage);
    auto *actionRow = new QHBoxLayout(m_installedActionsWrap);
    actionRow->setContentsMargins(0, 0, 0, 0);
    actionRow->setSpacing(6);
    m_toggle = new QPushButton(QStringLiteral("Disable"), m_installedActionsWrap);
    m_toggle->setObjectName(QStringLiteral("zedToggleButton"));
    m_toggle->setCursor(Qt::PointingHandCursor);
    m_toggle->setEnabled(false);
    m_toggle->setMinimumHeight(28);
    m_uninstall = new QPushButton(QStringLiteral("Uninstall"), m_installedActionsWrap);
    m_uninstall->setObjectName(QStringLiteral("zedUninstallButton"));
    m_uninstall->setCursor(Qt::PointingHandCursor);
    m_uninstall->setEnabled(false);
    m_uninstall->setMinimumHeight(28);
    actionRow->addWidget(m_toggle);
    actionRow->addStretch(1);
    actionRow->addWidget(m_uninstall);
    installedLayout->addWidget(m_installedActionsWrap);

    m_stack->addWidget(installedPage);

    connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) {
        if (m_stack) m_stack->setCurrentIndex(index);
    });
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &) { searchChanged(); });
    connect(m_category, &QComboBox::currentIndexChanged, this, [this](int) { searchChanged(); });
    connect(m_marketList, &QListWidget::currentRowChanged, this, [this](int) { marketplaceSelectionChanged(); });
    connect(m_marketList, &QListWidget::itemSelectionChanged, this, &ZedExtensionsPanel::marketplaceSelectionChanged);
    connect(m_marketList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        if (!item || !m_editorTabMode) return;
        const QString id = item->data(Qt::UserRole).toString();
        if (!id.isEmpty()) emit openExtensionRequested(id);
    });
    connect(m_marketList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (!item) return;
        if (m_editorTabMode) {
            const QString id = item->data(Qt::UserRole).toString();
            if (!id.isEmpty()) emit openExtensionRequested(id);
            return;
        }
        if (m_marketInstall && m_marketInstall->isEnabled()) m_marketInstall->click();
    });
    connect(m_marketInstall, &QPushButton::clicked, this, &ZedExtensionsPanel::installSelectedMarketplace);

    connect(m_installFolder, &QPushButton::clicked, this, &ZedExtensionsPanel::installFolder);
    connect(m_installWasm, &QPushButton::clicked, this, &ZedExtensionsPanel::installWasm);
    connect(m_rescan, &QPushButton::clicked, this, &ZedExtensionsPanel::rescan);
    connect(m_toggle, &QPushButton::clicked, this, &ZedExtensionsPanel::toggleSelected);
    connect(m_uninstall, &QPushButton::clicked, this, &ZedExtensionsPanel::uninstallSelected);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int) { selectionChanged(); });
    connect(m_list, &QListWidget::itemSelectionChanged, this, &ZedExtensionsPanel::selectionChanged);
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        if (!item || !m_editorTabMode) return;
        const QString id = item->data(Qt::UserRole).toString();
        if (!id.isEmpty()) emit openExtensionRequested(id);
    });

    if (m_host) {
        connect(m_host, &ZedExtensionHost::scanned, this, [this](const QStringList &) { refresh(); });
        connect(m_host, &ZedExtensionHost::catalogChanged, this, [this] { refreshMarketplace(); });
        connect(m_host, &ZedExtensionHost::installed, this, [this](const QString &id) {
            refresh();
            const ExtensionCatalogEntry *entry = m_host ? m_host->catalogEntry(id) : nullptr;
            m_status->setText(QStringLiteral("Installed %1").arg(entry ? entry->name : id));
            m_status->show();
            if (m_installingId == id) {
                setMarketplaceProgress(100, QStringLiteral("Installed"));
            }
        });
        connect(m_host, &ZedExtensionHost::uninstalled, this, [this](const QString &id) {
            refresh();
            const ExtensionCatalogEntry *entry = m_host ? m_host->catalogEntry(id) : nullptr;
            m_status->setText(QStringLiteral("Uninstalled %1").arg(entry ? entry->name : id));
            m_status->show();
        });
        connect(m_host, &ZedExtensionHost::installError, this, [this](const QString &id, const QString &error) {
            showError(id.isEmpty() ? error : QStringLiteral("%1: %2").arg(id, error));
            if (!m_installingId.isEmpty() && (id == m_installingId || id.isEmpty()))
                setMarketplaceProgress(0, error, true);
        });
        connect(m_host, &ZedExtensionHost::installStarted, this, [this](const QString &id) {
            m_installingId = id;
            setMarketplaceProgress(0, QStringLiteral("Starting download…"));
            refreshMarketplace();
            updateMarketplaceInstallState();
        });
        connect(m_host, &ZedExtensionHost::installProgress, this,
                [this](const QString &id, int percent, const QString &stage) {
                    if (id != m_installingId) return;
                    setMarketplaceProgress(percent, stage);
                });
        connect(m_host, &ZedExtensionHost::installFinished, this,
                [this](const QString &id, bool success, const QString &error) {
                    if (id != m_installingId) return;
                    if (success) {
                        setMarketplaceProgress(100, QStringLiteral("Installed"));
                        m_installingId.clear();
                        refreshMarketplace();
                    } else {
                        setMarketplaceProgress(0, error.isEmpty() ? QStringLiteral("Install failed") : error, true);
                        m_installingId.clear();
                        refreshMarketplace();
                    }
                    updateMarketplaceInstallState();
                });
    }

    showMarketplaceTab();
    refresh();
}

void ZedExtensionsPanel::setEditorTabMode(bool enabled)
{
    m_editorTabMode = enabled;
    // VS Code behavior: hide the cramped bottom detail pane and buttons in the
    // sidebar so clicking an extension opens a full details tab in the editor.
    if (m_marketDetail) m_marketDetail->setVisible(!enabled);
    if (m_marketActionsWrap) m_marketActionsWrap->setVisible(!enabled);
    if (m_detail) m_detail->setVisible(!enabled);
    if (m_installedActionsWrap) m_installedActionsWrap->setVisible(!enabled);
    if (m_list && enabled) {
        m_list->setMinimumHeight(0);
        m_list->setMaximumHeight(QWIDGETSIZE_MAX);
    }
    refreshInstalled();
}

void ZedExtensionsPanel::showMarketplaceTab()
{
    if (m_tabs) m_tabs->setCurrentIndex(0);
    if (m_stack) m_stack->setCurrentIndex(0);
}

void ZedExtensionsPanel::showInstalledTab()
{
    if (m_tabs) m_tabs->setCurrentIndex(1);
    if (m_stack) m_stack->setCurrentIndex(1);
}

QString ZedExtensionsPanel::selectedId() const
{
    const QListWidgetItem *item = m_list ? m_list->currentItem() : nullptr;
    return item ? item->data(Qt::UserRole).toString() : QString();
}

QString ZedExtensionsPanel::selectedMarketplaceId() const
{
    const QListWidgetItem *item = m_marketList ? m_marketList->currentItem() : nullptr;
    return item ? item->data(Qt::UserRole).toString() : QString();
}

void ZedExtensionsPanel::showError(const QString &message)
{
    m_status->hide();
    m_errors->setText(message);
    m_errors->show();
}

void ZedExtensionsPanel::refresh()
{
    refreshInstalled();
    refreshMarketplace();
}

void ZedExtensionsPanel::refreshInstalled()
{
    const QString keep = selectedId();
    m_list->blockSignals(true);
    m_list->clear();
    int restoreRow = -1;
    if (m_host) {
        const QVector<ZedExtension> &exts = m_host->extensions();
        for (const ZedExtension &ext : exts) {
            QString label = ext.name + QStringLiteral("  v") + ext.version;
            if (!ext.enabled) label += QStringLiteral("  (disabled)");
            const QIcon icon = extensionLogoIcon(ext.id, ext.name, 34);
            auto *item = new QListWidgetItem(icon, label, m_list);
            item->setData(Qt::UserRole, ext.id);
            item->setData(TitleRole, ext.name);
            item->setData(VersionRole, QStringLiteral("v") + ext.version);
            item->setData(DescriptionRole, ext.description.isEmpty() ? ext.id : ext.description);
            item->setData(PublisherRole, QString::fromLatin1(kPublisherName));
            item->setData(VerifiedRole, true);
            item->setData(MetaRole, ext.enabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled"));
            item->setData(StatusRole, ext.enabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled"));
            item->setData(StatusKindRole, ext.enabled ? 1 : 0);
            item->setToolTip(ext.description.isEmpty()
                                 ? QStringLiteral("%1 · %2").arg(ext.id, ext.wasmPath)
                                 : ext.description);
            if (ext.id == keep) restoreRow = m_list->count() - 1;
        }
    }
    if (restoreRow >= 0) m_list->setCurrentRow(restoreRow);
    else if (m_list->count() > 0) m_list->setCurrentRow(0);
    m_list->blockSignals(false);
    const bool hasInstalled = m_list->count() > 0;
    m_list->setVisible(hasInstalled);
    if (!m_editorTabMode) {
        m_list->setFixedHeight(hasInstalled ? qMin(m_list->count(), 8) * 58 + 2 : 0);
    }

    if (m_host && !m_host->errors().isEmpty()) {
        m_errors->setText(QStringLiteral("Skipped entries:\n• ") + m_host->errors().join(QStringLiteral("\n• ")));
        m_errors->show();
    } else if (m_host && m_host->errors().isEmpty() && m_status->isHidden()) {
        m_errors->hide();
    }
    if (!m_host || m_host->extensions().isEmpty()) {
        m_detail->setHtml(QStringLiteral(
            "<p><b>No extensions installed yet.</b></p>"
            "<p>Open the <b>Marketplace</b> tab to browse and install language and framework extensions. "
            "Extensions are Zed binary bundles containing <code>extension.toml</code> and a WebAssembly binary "
            "<code>extension.wasm</code> (core module or component model).</p>"
            "<p>You can also install a local extension folder or <code>.wasm</code> + manifest pair here. "
            "VS Code VSIX packages and <code>package.json</code> extensions are intentionally not supported.</p>"));
    }
    selectionChanged();
}

void ZedExtensionsPanel::refreshMarketplace()
{
    if (!m_marketList) return;
    const QString keep = selectedMarketplaceId();
    const QString query = m_search ? m_search->text().trimmed().toLower() : QString();
    const QString category = m_category ? m_category->currentText() : QStringLiteral("All");
    m_marketList->blockSignals(true);
    m_marketList->clear();
    int restoreRow = -1;
    int shown = 0;
    if (m_host) {
        const QVector<ExtensionCatalogEntry> &catalog = m_host->catalog();
        for (const ExtensionCatalogEntry &entry : catalog) {
            if (category != QStringLiteral("All") && categoryGroup(entry) != category) continue;
            if (!query.isEmpty()) {
                QStringList haystack{entry.id, entry.name, entry.description, entry.publisher, QString::fromLatin1(kPublisherName)};
                haystack << entry.tags << entry.categories << entry.languages << entry.features;
                bool match = false;
                for (const QString &part : haystack) {
                    if (part.contains(query, Qt::CaseInsensitive)) { match = true; break; }
                }
                if (!match) continue;
            }
            const bool installed = m_host->isInstalled(entry.id);
            const bool installing = entry.id == m_installingId;
            QString label = entry.name + QStringLiteral("  v") + entry.version;
            if (installed) label += QStringLiteral("   ✓ Installed");
            else if (installing) label += QStringLiteral("   ↓ Installing…");
            label += QStringLiteral("\n") + entry.description;
            auto *item = new QListWidgetItem(extensionLogoIcon(entry.id, entry.name, 38), label, m_marketList);
            item->setData(Qt::UserRole, entry.id);
            item->setData(Qt::UserRole + 1, categoryGroup(entry));
            item->setData(TitleRole, entry.name);
            item->setData(VersionRole, QStringLiteral("v") + entry.version);
            item->setData(DescriptionRole, entry.description);
            item->setData(PublisherRole, QString::fromLatin1(kPublisherName));
            item->setData(VerifiedRole, true);
            item->setData(MetaRole, QStringLiteral("%1 · %2").arg(QString::fromLatin1(kPublisherName), categoryGroup(entry)));
            item->setData(StatusRole, installed ? QStringLiteral("Installed")
                                                : (installing ? QStringLiteral("Installing…") : QString()));
            item->setData(StatusKindRole, installed ? 1 : (installing ? 2 : 0));
            item->setToolTip(entry.description);
            if (entry.id == keep) restoreRow = m_marketList->count() - 1;
            ++shown;
        }
    }
    if (restoreRow >= 0) m_marketList->setCurrentRow(restoreRow);
    else if (m_marketList->count() > 0) m_marketList->setCurrentRow(0);
    m_marketList->blockSignals(false);
    if (m_marketCount) {
        const int total = m_host ? m_host->catalog().size() : 0;
        m_marketCount->setText(shown == total ? QStringLiteral("%1 extensions").arg(total)
                                              : QStringLiteral("%1 of %2").arg(shown).arg(total));
    }
    marketplaceSelectionChanged();
}

void ZedExtensionsPanel::searchChanged()
{
    refreshMarketplace();
}

void ZedExtensionsPanel::selectionChanged()
{
    const QString id = selectedId();
    m_toggle->setEnabled(!id.isEmpty());
    m_uninstall->setEnabled(!id.isEmpty());
    if (!id.isEmpty() && m_host) {
        const bool enabled = m_host->isEnabled(id);
        m_toggle->setText(enabled ? QStringLiteral("Disable") : QStringLiteral("Enable"));
    }
    updateDetail();
}

void ZedExtensionsPanel::updateDetail()
{
    const QString id = selectedId();
    if (id.isEmpty() || !m_host) return;
    const ZedExtension *found = m_host->extension(id);
    if (!found) return;
    const ZedExtension &ext = *found;
    auto esc = [](const QString &s) { return s.toHtmlEscaped(); };
    const ExtensionCatalogEntry *catalog = m_host->catalogEntry(ext.id);
    QString html;
    html += QStringLiteral("<h3>%1 <span style='font-weight:400'>v%2</span></h3>")
                .arg(esc(ext.name), esc(ext.version));
    if (!ext.description.isEmpty())
        html += QStringLiteral("<p>%1</p>").arg(esc(ext.description));
    html += QStringLiteral("<p><b>Status:</b> %1<br><b>Publisher:</b> %2 <span style='color:#2F81F7'>✓</span>")
                .arg(ext.enabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled"),
                     QString::fromLatin1(kPublisherName));
    if (!ext.repository.isEmpty())
        html += QStringLiteral("<br><b>Repository:</b> <a href='%1'>%1</a>").arg(esc(ext.repository));
    html += QStringLiteral("<br><b>Package:</b> %1 WebAssembly · %2 bytes</p>")
                .arg(ext.component ? QStringLiteral("component-model") : QStringLiteral("core"),
                     QString::number(ext.wasm.size));
    if (!ext.features.isEmpty()) {
        html += QStringLiteral("<p><b>Features</b></p><ul>");
        for (const QString &feature : ext.features)
            html += QStringLiteral("<li>%1</li>").arg(esc(feature));
        html += QStringLiteral("</ul>");
    }
    if (!ext.provides.isEmpty())
        html += QStringLiteral("<p><b>Provides:</b> %1</p>").arg(esc(ext.provides.join(QStringLiteral(", "))));
    if (!ext.languagePaths.isEmpty())
        html += QStringLiteral("<p><b>Languages:</b> %1</p>").arg(esc(ext.languagePaths.join(QStringLiteral(", "))));
    if (!ext.snippetPaths.isEmpty())
        html += QStringLiteral("<p><b>Snippets:</b> %1</p>").arg(esc(ext.snippetPaths.join(QStringLiteral(", "))));
    if (!ext.languageServerNames.isEmpty())
        html += QStringLiteral("<p><b>Language servers:</b> %1</p>").arg(esc(ext.languageServerNames.join(QStringLiteral(", "))));
    if (!ext.themePaths.isEmpty())
        html += QStringLiteral("<p><b>Themes:</b> %1</p>").arg(esc(ext.themePaths.join(QStringLiteral(", "))));
    if (!ext.grammarNames.isEmpty())
        html += QStringLiteral("<p><b>Grammars:</b> %1</p>").arg(esc(ext.grammarNames.join(QStringLiteral(", "))));
    html += QStringLiteral("<p style='color:%1'><b>Identifier:</b> %2<br><b>Location:</b> %3<br><b>Metadata section:</b> %4</p>")
                .arg(ThemeManager::instance().color(ThemeKeys::secondaryText).name(),
                     esc(ext.id), esc(ext.path),
                     ext.hasMetadata ? QStringLiteral("yes") : QStringLiteral("none"));
    if (catalog && !catalog->downloadUrl.isEmpty())
        html += QStringLiteral("<p><a href='%1'>Open GitHub Release</a></p>").arg(esc(catalog->downloadUrl));
    m_detail->setHtml(html);
}

void ZedExtensionsPanel::marketplaceSelectionChanged()
{
    updateMarketplaceDetail();
    updateMarketplaceInstallState();
}

void ZedExtensionsPanel::updateMarketplaceDetail()
{
    const QString id = selectedMarketplaceId();
    if (id.isEmpty() || !m_host) {
        if (m_marketDetail) m_marketDetail->clear();
        return;
    }
    const ExtensionCatalogEntry *found = m_host->catalogEntry(id);
    if (!found) return;
    const ExtensionCatalogEntry &entry = *found;
    auto esc = [](const QString &s) { return s.toHtmlEscaped(); };
    const bool installed = m_host->isInstalled(entry.id);
    const bool enabled = installed ? m_host->isEnabled(entry.id) : false;
    QString html;
    html += QStringLiteral("<h3 style='margin:0 0 3px 0'>%1 <span style='font-weight:400'>v%2</span></h3>")
                .arg(esc(entry.name), esc(entry.version));
    html += QStringLiteral("<p style='margin-top:0'>%1</p>").arg(esc(entry.description));
    QStringList badges;
    badges << QStringLiteral("%1 <span style='color:#2F81F7'>✓</span>").arg(QString::fromLatin1(kPublisherName));
    for (const QString &cat : entry.categories) badges << esc(cat);
    if (installed) badges << QStringLiteral("<b>%1</b>").arg(enabled ? QStringLiteral("Installed") : QStringLiteral("Disabled"));
    html += QStringLiteral("<p><b>%1</b></p>").arg(badges.join(QStringLiteral(" · ")));
    if (!entry.features.isEmpty()) {
        html += QStringLiteral("<p><b>Features</b></p><ul style='margin-top:0'>");
        for (const QString &feature : entry.features)
            html += QStringLiteral("<li>%1</li>").arg(esc(feature));
        html += QStringLiteral("</ul>");
    }
    if (!entry.languages.isEmpty())
        html += QStringLiteral("<p><b>Languages:</b> %1</p>").arg(esc(entry.languages.join(QStringLiteral(", "))));
    if (!entry.tags.isEmpty())
        html += QStringLiteral("<p><b>Tags:</b> %1</p>").arg(esc(entry.tags.join(QStringLiteral(", "))));
    if (entry.size > 0)
        html += QStringLiteral("<p><b>Package:</b> %1 · <a href='%2'>GitHub Release</a></p>")
                    .arg(esc(formatBytes(entry.size)), esc(entry.downloadUrl));
    if (!entry.source.isEmpty())
        html += QStringLiteral("<p><b>Source:</b> %1</p>").arg(esc(entry.source));
    m_marketDetail->setHtml(html);
}

void ZedExtensionsPanel::updateMarketplaceInstallState()
{
    if (!m_marketInstall) return;
    const QString id = selectedMarketplaceId();
    if (id.isEmpty() || !m_host) {
        m_marketInstall->setEnabled(false);
        m_marketInstall->setText(QStringLiteral("Install"));
        return;
    }
    if (m_installingId == id) {
        m_marketInstall->setEnabled(false);
        m_marketInstall->setText(QStringLiteral("Installing…"));
        return;
    }
    if (m_host->isInstalled(id)) {
        m_marketInstall->setEnabled(false);
        m_marketInstall->setText(m_host->isEnabled(id) ? QStringLiteral("Installed ✓") : QStringLiteral("Disabled"));
        return;
    }
    m_marketInstall->setEnabled(!m_host->catalogEntry(id) || !m_host->catalogEntry(id)->downloadUrl.isEmpty());
    m_marketInstall->setText(QStringLiteral("Install"));
}

void ZedExtensionsPanel::setMarketplaceProgress(int percent, const QString &stage, bool error)
{
    if (!m_marketProgress || !m_marketStatus) return;
    const int clamped = qBound(0, percent, 100);
    m_marketProgress->setRange(0, 100);
    m_marketProgress->setValue(clamped);
    m_marketProgress->setVisible(!error && (clamped > 0 || !stage.isEmpty()));
    m_marketStatus->setProperty("error", error);
    m_marketStatus->style()->unpolish(m_marketStatus);
    m_marketStatus->style()->polish(m_marketStatus);
    const QString text = error ? stage
                               : (stage.isEmpty() ? QStringLiteral("%1%").arg(clamped)
                                                  : QStringLiteral("%1 %2%").arg(stage).arg(clamped));
    m_marketStatus->setText(text);
    m_marketStatus->show();
}

void ZedExtensionsPanel::installSelectedMarketplace()
{
    if (!m_host) return;
    const QString id = selectedMarketplaceId();
    if (id.isEmpty() || m_host->isInstalled(id) || !m_installingId.isEmpty()) return;
    m_installingId = id;
    setMarketplaceProgress(0, QStringLiteral("Starting download…"));
    updateMarketplaceInstallState();
    m_host->installFromCatalog(id);
}

void ZedExtensionsPanel::installFolder()
{
    if (!m_host) return;
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Install Zed extension folder"),
        QDir::homePath(), QFileDialog::ShowDirsOnly);
    if (dir.isEmpty()) return;
    QString error;
    if (!m_host->installFromDirectory(dir, &error)) showError(error);
}

void ZedExtensionsPanel::installWasm()
{
    if (!m_host) return;
    const QString wasm = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select extension.wasm"), QDir::homePath(),
        QStringLiteral("WebAssembly binary (*.wasm);;All files (*)"));
    if (wasm.isEmpty()) return;
    const QString manifest = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select extension.toml"), QFileInfo(wasm).absolutePath(),
        QStringLiteral("Zed extension manifest (extension.toml *.toml);;All files (*)"));
    if (manifest.isEmpty()) return;
    QString error;
    if (!m_host->installFromWasm(wasm, manifest, &error)) showError(error);
}

void ZedExtensionsPanel::rescan()
{
    if (!m_host) return;
    m_host->scan();
    m_host->applyContributions();
    m_status->setText(QStringLiteral("Scanned %1 extension(s)").arg(m_host->extensions().size()));
    m_status->show();
    refresh();
}

void ZedExtensionsPanel::toggleSelected()
{
    const QString id = selectedId();
    if (id.isEmpty() || !m_host) return;
    m_host->setEnabled(id, !m_host->isEnabled(id));
    refresh();
}

void ZedExtensionsPanel::uninstallSelected()
{
    const QString id = selectedId();
    if (id.isEmpty() || !m_host) return;
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Uninstall extension"),
        QStringLiteral("Remove the Zed extension \"%1\" from %2?").arg(id, m_host->extensionsDir()));
    if (answer != QMessageBox::Yes) return;
    if (!m_host->uninstall(id)) showError(QStringLiteral("Could not uninstall %1").arg(id));
    else refresh();
}

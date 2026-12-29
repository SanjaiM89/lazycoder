#include "ide/ui/FileIcons.h"
#include "ide/ui/Theme.h"
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QMap>
#include <QPainter>
#include <QPixmap>

namespace {
// label, background, dark-text?
struct LangDef {
    const char *label;
    const char *bg;
    bool darkText = false;
};

const QMap<QString, LangDef> &byExtension() {
    static const QMap<QString, LangDef> table = {
        {QStringLiteral("js"), {"JS", "#F1E05A", true}},
        {QStringLiteral("jsx"), {"JS", "#F1E05A", true}},
        {QStringLiteral("mjs"), {"JS", "#F1E05A", true}},
        {QStringLiteral("cjs"), {"JS", "#F1E05A", true}},
        {QStringLiteral("ts"), {"TS", "#3178C6"}},
        {QStringLiteral("mts"), {"TS", "#3178C6"}},
        {QStringLiteral("cts"), {"TS", "#3178C6"}},
        {QStringLiteral("tsx"), {"TS", "#3178C6"}},
        {QStringLiteral("py"), {"Py", "#3776AB"}},
        {QStringLiteral("pyi"), {"Py", "#3776AB"}},
        {QStringLiteral("cpp"), {"C+", "#659AD2"}},
        {QStringLiteral("cc"), {"C+", "#659AD2"}},
        {QStringLiteral("cxx"), {"C+", "#659AD2"}},
        {QStringLiteral("h"), {"H", "#659AD2"}},
        {QStringLiteral("hpp"), {"H", "#659AD2"}},
        {QStringLiteral("hxx"), {"H", "#659AD2"}},
        {QStringLiteral("c"), {"C", "#A8B9CC", true}},
        {QStringLiteral("rs"), {"Rs", "#CE422B"}},
        {QStringLiteral("go"), {"Go", "#00ADD8"}},
        {QStringLiteral("java"), {"Ja", "#ED8B00"}},
        {QStringLiteral("kt"), {"Kt", "#7F52FF"}},
        {QStringLiteral("kts"), {"Kt", "#7F52FF"}},
        {QStringLiteral("rb"), {"Rb", "#CC342D"}},
        {QStringLiteral("php"), {"Php", "#777BB4"}},
        {QStringLiteral("swift"), {"Sw", "#F05138"}},
        {QStringLiteral("cs"), {"C#", "#178600"}},
        {QStringLiteral("dart"), {"D", "#0175C2"}},
        {QStringLiteral("lua"), {"L", "#000080"}},
        {QStringLiteral("r"), {"R", "#276DC3"}},
        {QStringLiteral("pl"), {"Pl", "#71717A"}},
        {QStringLiteral("hs"), {"Hs", "#5E5086"}},
        {QStringLiteral("ex"), {"Ex", "#6E4A7E"}},
        {QStringLiteral("exs"), {"Ex", "#6E4A7E"}},
        {QStringLiteral("sql"), {"SQL", "#E38C00"}},
        {QStringLiteral("html"), {"<>", "#E34F26"}},
        {QStringLiteral("htm"), {"<>", "#E34F26"}},
        {QStringLiteral("vue"), {"V", "#41B883", true}},
        {QStringLiteral("svelte"), {"S", "#FF3E00"}},
        {QStringLiteral("css"), {"{}", "#2965F1"}},
        {QStringLiteral("scss"), {"{}", "#C6538C"}},
        {QStringLiteral("less"), {"{}", "#1D365D"}},
        {QStringLiteral("json"), {"{}", "#CBCB41", true}},
        {QStringLiteral("jsonc"), {"{}", "#CBCB41", true}},
        {QStringLiteral("md"), {"MD", "#519ABA"}},
        {QStringLiteral("markdown"), {"MD", "#519ABA"}},
        {QStringLiteral("tex"), {"Tx", "#71717A"}},
        {QStringLiteral("yml"), {"Y", "#CB171E"}},
        {QStringLiteral("yaml"), {"Y", "#CB171E"}},
        {QStringLiteral("toml"), {"T", "#71717A"}},
        {QStringLiteral("ini"), {"=", "#71717A"}},
        {QStringLiteral("cfg"), {"=", "#71717A"}},
        {QStringLiteral("conf"), {"=", "#71717A"}},
        {QStringLiteral("xml"), {"<>", "#E37933"}},
        {QStringLiteral("svg"), {"SVG", "#FFB13B"}},
        {QStringLiteral("png"), {"Img", "#A074C4"}},
        {QStringLiteral("jpg"), {"Img", "#A074C4"}},
        {QStringLiteral("jpeg"), {"Img", "#A074C4"}},
        {QStringLiteral("gif"), {"Img", "#A074C4"}},
        {QStringLiteral("bmp"), {"Img", "#A074C4"}},
        {QStringLiteral("ico"), {"Img", "#A074C4"}},
        {QStringLiteral("webp"), {"Img", "#A074C4"}},
        {QStringLiteral("pdf"), {"PDF", "#EC1C24"}},
        {QStringLiteral("zip"), {"Z", "#71717A"}},
        {QStringLiteral("tar"), {"Z", "#71717A"}},
        {QStringLiteral("gz"), {"Z", "#71717A"}},
        {QStringLiteral("7z"), {"Z", "#71717A"}},
        {QStringLiteral("rar"), {"Z", "#71717A"}},
        {QStringLiteral("exe"), {"Bin", "#52525B"}},
        {QStringLiteral("dll"), {"Bin", "#52525B"}},
        {QStringLiteral("so"), {"Bin", "#52525B"}},
        {QStringLiteral("dylib"), {"Bin", "#52525B"}},
        {QStringLiteral("mp3"), {"M", "#A074C4"}},
        {QStringLiteral("wav"), {"M", "#A074C4"}},
        {QStringLiteral("mp4"), {"M", "#A074C4"}},
        {QStringLiteral("mov"), {"M", "#A074C4"}},
        {QStringLiteral("mkv"), {"M", "#A074C4"}},
        {QStringLiteral("ttf"), {"Aa", "#3B82F6"}},
        {QStringLiteral("otf"), {"Aa", "#3B82F6"}},
        {QStringLiteral("woff"), {"Aa", "#3B82F6"}},
        {QStringLiteral("woff2"), {"Aa", "#3B82F6"}},
        {QStringLiteral("sh"), {"$", "#4EAA25"}},
        {QStringLiteral("bash"), {"$", "#4EAA25"}},
        {QStringLiteral("zsh"), {"$", "#4EAA25"}},
        {QStringLiteral("fish"), {"$", "#4EAA25"}},
        {QStringLiteral("ps1"), {"PS", "#5391FE"}},
        {QStringLiteral("bat"), {">_", "#71717A"}},
        {QStringLiteral("cmd"), {">_", "#71717A"}},
        {QStringLiteral("txt"), {"T", "#71717A"}},
        {QStringLiteral("log"), {"T", "#71717A"}},
        {QStringLiteral("env"), {"E", "#4EAA25"}},
        {QStringLiteral("lock"), {"L", "#71717A"}},
    };
    return table;
}

const QMap<QString, LangDef> &byBasename() {
    static const QMap<QString, LangDef> table = {
        {QStringLiteral("dockerfile"), {"Dc", "#2496ED"}},
        {QStringLiteral("docker-compose.yml"), {"Dc", "#2496ED"}},
        {QStringLiteral("docker-compose.yaml"), {"Dc", "#2496ED"}},
        {QStringLiteral(".dockerignore"), {"Dc", "#2496ED"}},
        {QStringLiteral("cmakelists.txt"), {"CM", "#DC322F"}},
        {QStringLiteral("makefile"), {"M", "#427819"}},
        {QStringLiteral("gnumakefile"), {"M", "#427819"}},
        {QStringLiteral(".gitignore"), {"G", "#F05032"}},
        {QStringLiteral(".gitattributes"), {"G", "#F05032"}},
        {QStringLiteral(".gitmodules"), {"G", "#F05032"}},
        {QStringLiteral("package.json"), {"{}", "#CBCB41", true}},
        {QStringLiteral("package-lock.json"), {"L", "#71717A"}},
        {QStringLiteral("tsconfig.json"), {"{}", "#CBCB41", true}},
        {QStringLiteral("cargo.toml"), {"T", "#71717A"}},
        {QStringLiteral("cargo.lock"), {"L", "#71717A"}},
        {QStringLiteral("go.mod"), {"Go", "#00ADD8"}},
        {QStringLiteral("go.sum"), {"Go", "#00ADD8"}},
        {QStringLiteral("requirements.txt"), {"T", "#3776AB"}},
        {QStringLiteral(".editorconfig"), {"=", "#71717A"}},
        {QStringLiteral("license"), {"©", "#71717A"}},
        {QStringLiteral("license.md"), {"©", "#71717A"}},
        {QStringLiteral("license.txt"), {"©", "#71717A"}},
        {QStringLiteral("copying"), {"©", "#71717A"}},
    };
    return table;
}

QPixmap renderBadge(const QString &label, const QColor &bg, const QColor &fg, int size) {
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const int m = size / 8;
    p.setBrush(bg);
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(m / 2, m / 2, size - m, size - m, size / 5, size / 5);
    QFont font(QStringLiteral("DejaVu Sans"));
    font.setBold(true);
    int px = size / 2 - 1;
    // Shrink until the label fits the tile.
    for (; px >= 5; --px) {
        font.setPixelSize(px);
        if (QFontMetrics(font).horizontalAdvance(label) <= size - m - 2) break;
    }
    p.setFont(font);
    p.setPen(fg);
    p.drawText(pm.rect(), Qt::AlignCenter, label);
    return pm;
}

QPixmap renderFolder(int size, bool open) {
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    const QColor back = desaturate(open ? QColor("#E8B84B") : QColor("#C99A3F"));
    const QColor front = desaturate(open ? QColor("#F5C95C") : QColor("#D9A441"));
    const int m = size / 8;
    // Back plate + tab.
    p.setBrush(back);
    p.drawRoundedRect(m / 2, size / 4, size - m, size - size / 4 - m / 2, 1, 1);
    p.drawRoundedRect(m / 2, size / 5, size / 3, size / 5, 1, 1);
    // Front plate (slightly lower when open).
    p.setBrush(front);
    const int top = open ? size / 3 + 1 : size / 3;
    p.drawRoundedRect(m / 2, top, size - m, size - top - m / 2, 1, 1);
    return pm;
}

QIcon makeIcon(const QString &label, const QString &bg, bool darkText) {
    QIcon icon;
    const QColor fg = darkText ? QColor("#1F2937") : Qt::white;
    icon.addPixmap(renderBadge(label, desaturate(QColor(bg)), fg, 16));
    icon.addPixmap(renderBadge(label, desaturate(QColor(bg)), fg, 32));
    return icon;
}
} // namespace

QIcon FileIcons::iconForFile(const QString &fileName) {
    static QMap<QString, QIcon> cache;
    const QString lower = QFileInfo(fileName).fileName().toLower();
    auto cached = cache.find(lower);
    if (cached != cache.end()) return cached.value();

    QIcon icon;
    auto baseIt = byBasename().find(lower);
    if (baseIt != byBasename().end()) {
        icon = makeIcon(QString::fromUtf8(baseIt->label), QString::fromUtf8(baseIt->bg), baseIt->darkText);
    } else {
        const QString ext = lower.section(QLatin1Char('.'), -1);
        auto it = (ext == lower) ? byExtension().end() : byExtension().find(ext);
        if (it != byExtension().end()) {
            icon = makeIcon(QString::fromUtf8(it->label), QString::fromUtf8(it->bg), it->darkText);
        } else {
            icon = makeIcon(QStringLiteral("•"), QStringLiteral("#52525B"), false);
        }
    }
    cache.insert(lower, icon);
    return icon;
}

QIcon FileIcons::folderIcon(bool open) {
    static QIcon closed;
    static QIcon opened;
    static bool init = false;
    if (!init) {
        init = true;
        closed.addPixmap(renderFolder(16, false));
        closed.addPixmap(renderFolder(32, false));
        opened.addPixmap(renderFolder(16, true));
        opened.addPixmap(renderFolder(32, true));
    }
    return open ? opened : closed;
}

QIcon ViginityIconProvider::icon(const QFileInfo &info) const {
    if (info.isDir()) return FileIcons::folderIcon(false);
    return FileIcons::iconForFile(info.fileName());
}

QIcon ViginityIconProvider::icon(IconType type) const {
    if (type == Folder) return FileIcons::folderIcon(false);
    return QFileIconProvider::icon(type);
}

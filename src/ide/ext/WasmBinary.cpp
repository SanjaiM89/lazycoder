#include "ide/ext/WasmBinary.h"

#include <QFile>
#include <QJsonDocument>

namespace {

quint32 readU32(const QByteArray &b, int &pos, bool *ok)
{
    quint32 result = 0;
    int shift = 0;
    while (pos < b.size() && shift < 35) {
        const quint8 byte = quint8(b.at(pos++));
        result |= quint32(byte & 0x7f) << shift;
        if (!(byte & 0x80)) {
            if (ok) *ok = true;
            return result;
        }
        shift += 7;
    }
    if (ok) *ok = false;
    return 0;
}

QString readName(const QByteArray &b, int &pos, bool *ok)
{
    const quint32 len = readU32(b, pos, ok);
    if (!ok || !*ok || len > quint32(b.size() - pos)) { if (ok) *ok = false; return {}; }
    const QString name = QString::fromUtf8(b.constData() + pos, int(len));
    pos += int(len);
    return name;
}

} // namespace

WasmInfo inspectWasmBinary(const QByteArray &bytes)
{
    WasmInfo info;
    info.size = bytes.size();
    if (bytes.size() < 8) { info.error = QStringLiteral("binary too small for WebAssembly header"); return info; }
    if (bytes.mid(0, 4) != QByteArray("\0asm", 4)) {
        info.error = QStringLiteral("not a WebAssembly binary (bad magic)");
        return info;
    }
    const quint8 b4 = quint8(bytes.at(4));
    const quint8 b5 = quint8(bytes.at(5));
    const quint8 b6 = quint8(bytes.at(6));
    const quint8 b7 = quint8(bytes.at(7));
    if (b4 == 1 && b5 == 0 && b6 == 0 && b7 == 0) {
        info.component = false;
    } else if (b4 == 0x0d && b5 == 0 && b6 == 1 && b7 == 0) {
        info.component = true;
    } else {
        info.error = QStringLiteral("unsupported WebAssembly version %1.%2.%3.%4")
                         .arg(b4).arg(b5).arg(b6).arg(b7);
        return info;
    }

    int pos = 8;
    while (pos < bytes.size()) {
        const quint8 id = quint8(bytes.at(pos++));
        bool ok = false;
        const quint32 size = readU32(bytes, pos, &ok);
        if (!ok || size > quint32(bytes.size() - pos)) {
            info.error = QStringLiteral("truncated WebAssembly section");
            return info;
        }
        const int start = pos;
        const int end = pos + int(size);
        if (id == 0) {
            int p = start;
            bool nameOk = false;
            const QString name = readName(bytes, p, &nameOk);
            if (nameOk) {
                info.customSections.append(name);
                if (name.contains(QStringLiteral("zed"), Qt::CaseInsensitive)
                    || name.contains(QStringLiteral("lazycoder"), Qt::CaseInsensitive)
                    || name.contains(QStringLiteral("metadata"), Qt::CaseInsensitive)) {
                    const QByteArray payload = bytes.mid(p, end - p).trimmed();
                    const int brace = payload.indexOf('{');
                    if (brace >= 0) {
                        const QJsonDocument doc = QJsonDocument::fromJson(payload.mid(brace));
                        if (doc.isObject()) {
                            info.metadata = doc.object();
                            info.hasMetadata = true;
                        }
                    }
                }
            }
        } else if (id == 7 && !info.component) {
            int p = start;
            bool okCount = false;
            const quint32 count = readU32(bytes, p, &okCount);
            if (okCount) {
                for (quint32 i = 0; i < count && p < end; ++i) {
                    bool nameOk = false;
                    const QString name = readName(bytes, p, &nameOk);
                    if (!nameOk) break;
                    if (p < end) ++p; // kind
                    bool idxOk = false;
                    readU32(bytes, p, &idxOk);
                    if (!idxOk) break;
                    info.exports.append(name);
                }
            }
        }
        pos = end;
    }
    info.valid = true;
    return info;
}

WasmInfo inspectWasmFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        WasmInfo info;
        info.error = QStringLiteral("cannot read %1: %2").arg(path, file.errorString());
        return info;
    }
    return inspectWasmBinary(file.readAll());
}

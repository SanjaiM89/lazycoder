#include "ide/ext/MiniToml.h"

#include <QJsonArray>
#include <QJsonValue>
#include <QStringList>

namespace {

class Parser {
public:
    explicit Parser(const QString &text) : s_(text) {}

    bool parse(QJsonObject *out, QString *error) {
        root_ = QJsonObject();
        currentPath_.clear();
        while (true) {
            skipSpaceAndComments();
            if (eof()) break;
            if (peek() == QLatin1Char('\n') || peek() == QLatin1Char('\r')) { get(); continue; }
            if (peek() == QLatin1Char('[')) {
                if (!parseHeader()) { if (error) *error = err_; return false; }
                continue;
            }
            const QStringList key = parseKey();
            if (key.isEmpty()) { if (error) *error = err_.isEmpty() ? QStringLiteral("expected key") : err_; return false; }
            skipInlineSpace();
            if (peek() != QLatin1Char('=')) { if (error) *error = QStringLiteral("expected '=' after %1").arg(key.join(QLatin1Char('.'))); return false; }
            get();
            skipInlineSpace();
            const QJsonValue value = parseValue();
            if (failed_) { if (error) *error = err_; return false; }
            QStringList full = currentPath_;
            full.append(key);
            root_ = setPath(root_, full, 0, value).toObject();
            skipInlineSpace();
            if (!eof() && peek() != QLatin1Char('\n') && peek() != QLatin1Char('\r')) {
                if (error) *error = QStringLiteral("unexpected trailing text after value");
                return false;
            }
        }
        *out = root_;
        return true;
    }

private:
    QChar peek(int offset = 0) const { return pos_ + offset < s_.size() ? s_.at(pos_ + offset) : QChar(); }
    bool eof() const { return pos_ >= s_.size(); }
    QChar get() { return pos_ < s_.size() ? s_.at(pos_++) : QChar(); }
    void skipInlineSpace() { while (!eof() && (peek() == QLatin1Char(' ') || peek() == QLatin1Char('\t'))) ++pos_; }
    void skipSpaceAndComments() {
        while (!eof()) {
            if (peek() == QLatin1Char(' ') || peek() == QLatin1Char('\t') || peek() == QLatin1Char('\r') || peek() == QLatin1Char('\n')) {
                ++pos_;
            } else if (peek() == QLatin1Char('#')) {
                while (!eof() && peek() != QLatin1Char('\n')) ++pos_;
            } else {
                break;
            }
        }
    }
    void skipLine() { while (!eof() && peek() != QLatin1Char('\n')) ++pos_; }

    bool fail(const QString &msg) { failed_ = true; err_ = msg; return false; }

    QString parseBasicString() {
        const QChar quote = get();
        QString out;
        if (peek() == quote && peek(1) == quote) {
            // triple-quoted string (basic support)
            pos_ += 2;
            while (!eof()) {
                if (peek() == quote && peek(1) == quote && peek(2) == quote) { pos_ += 3; break; }
                QChar c = get();
                if (c == QLatin1Char('\\') && !eof()) {
                    const QChar e = get();
                    if (e == QLatin1Char('n')) out += QLatin1Char('\n');
                    else if (e == QLatin1Char('t')) out += QLatin1Char('\t');
                    else if (e == QLatin1Char('r')) out += QLatin1Char('\r');
                    else out += e;
                } else out += c;
            }
            return out;
        }
        while (!eof()) {
            QChar c = get();
            if (c == quote) return out;
            if (c == QLatin1Char('\\') && !eof()) {
                const QChar e = get();
                if (e == QLatin1Char('n')) out += QLatin1Char('\n');
                else if (e == QLatin1Char('t')) out += QLatin1Char('\t');
                else if (e == QLatin1Char('r')) out += QLatin1Char('\r');
                else if (e == QLatin1Char('"')) out += QLatin1Char('"');
                else if (e == QLatin1Char('\\')) out += QLatin1Char('\\');
                else if (e == QLatin1Char('u')) {
                    const QString hex = s_.mid(pos_, 4);
                    pos_ += 4;
                    bool ok = false;
                    const uint cp = hex.toUInt(&ok, 16);
                    if (ok) out += QChar(cp);
                } else out += e;
            } else {
                out += c;
            }
        }
        fail(QStringLiteral("unterminated string"));
        return out;
    }

    QString parseLiteralString() {
        get();
        QString out;
        while (!eof()) {
            const QChar c = get();
            if (c == QLatin1Char('\'')) return out;
            out += c;
        }
        fail(QStringLiteral("unterminated literal string"));
        return out;
    }

    QStringList parseKey() {
        QStringList parts;
        QString current;
        while (!eof()) {
            skipInlineSpace();
            const QChar c = peek();
            if (c == QLatin1Char('"')) {
                current += parseBasicString();
            } else if (c == QLatin1Char('\'')) {
                current += parseLiteralString();
            } else {
                while (!eof()) {
                    const QChar k = peek();
                    if (k == QLatin1Char('=') || k == QLatin1Char('.') || k == QLatin1Char(']')
                        || k == QLatin1Char(',') || k == QLatin1Char('}') || k.isSpace()
                        || k == QLatin1Char('\n') || k == QLatin1Char('\r'))
                        break;
                    current += get();
                }
            }
            skipInlineSpace();
            if (peek() == QLatin1Char('.')) {
                get();
                parts.append(current.trimmed());
                current.clear();
                continue;
            }
            break;
        }
        if (!current.trimmed().isEmpty()) parts.append(current.trimmed());
        return parts;
    }

    bool parseHeader() {
        get(); // '['
        const bool arrayTable = peek() == QLatin1Char('[');
        if (arrayTable) get();
        skipInlineSpace();
        const QStringList path = parseKey();
        skipInlineSpace();
        if (peek() != QLatin1Char(']')) return fail(QStringLiteral("unterminated table header"));
        get();
        if (arrayTable) {
            if (peek() != QLatin1Char(']')) return fail(QStringLiteral("unterminated array table header"));
            get();
            QJsonValue existing = getPath(root_, path, 0);
            QJsonArray arr = existing.toArray();
            const int index = arr.size();
            arr.append(QJsonObject());
            root_ = setPath(root_, path, 0, arr).toObject();
            currentPath_ = path;
            currentPath_.append(QStringLiteral("#%1").arg(index));
        } else {
            QJsonValue existing = getPath(root_, path, 0);
            if (!existing.isObject()) root_ = setPath(root_, path, 0, QJsonObject()).toObject();
            currentPath_ = path;
        }
        skipInlineSpace();
        if (peek() == QLatin1Char('#')) skipLine();
        if (!eof() && peek() != QLatin1Char('\n') && peek() != QLatin1Char('\r'))
            return fail(QStringLiteral("unexpected text after table header"));
        return true;
    }

    QJsonValue parseValue() {
        skipInlineSpace();
        if (eof()) { fail(QStringLiteral("expected value")); return {}; }
        const QChar c = peek();
        if (c == QLatin1Char('"')) return parseBasicString();
        if (c == QLatin1Char('\'')) return parseLiteralString();
        if (c == QLatin1Char('[')) {
            get();
            QJsonArray arr;
            skipInlineSpace();
            while (!eof() && peek() != QLatin1Char(']')) {
                if (peek() == QLatin1Char('\n') || peek() == QLatin1Char('\r') || peek() == QLatin1Char('#')) {
                    skipSpaceAndComments();
                    continue;
                }
                arr.append(parseValue());
                if (failed_) return {};
                skipSpaceAndComments();
                if (peek() == QLatin1Char(',')) { get(); skipSpaceAndComments(); }
                else if (peek() != QLatin1Char(']')) { fail(QStringLiteral("expected ',' or ']' in array")); return {}; }
            }
            if (peek() != QLatin1Char(']')) { fail(QStringLiteral("unterminated array")); return {}; }
            get();
            return arr;
        }
        if (c == QLatin1Char('{')) {
            get();
            QJsonObject obj;
            skipInlineSpace();
            while (!eof() && peek() != QLatin1Char('}')) {
                const QStringList key = parseKey();
                if (key.isEmpty()) { fail(QStringLiteral("expected key in inline table")); return {}; }
                skipInlineSpace();
                if (peek() != QLatin1Char('=')) { fail(QStringLiteral("expected '=' in inline table")); return {}; }
                get();
                skipInlineSpace();
                const QJsonValue v = parseValue();
                if (failed_) return {};
                obj = setPath(obj, key, 0, v).toObject();
                skipInlineSpace();
                if (peek() == QLatin1Char(',')) { get(); skipInlineSpace(); }
                else if (peek() != QLatin1Char('}')) { fail(QStringLiteral("expected ',' or '}' in inline table")); return {}; }
            }
            if (peek() != QLatin1Char('}')) { fail(QStringLiteral("unterminated inline table")); return {}; }
            get();
            return obj;
        }
        QString token;
        while (!eof()) {
            const QChar t = peek();
            if (t == QLatin1Char('\n') || t == QLatin1Char('\r') || t == QLatin1Char(',') || t == QLatin1Char(']')
                || t == QLatin1Char('}') || t == QLatin1Char('#') || t.isSpace())
                break;
            token += get();
        }
        if (token == QStringLiteral("true")) return true;
        if (token == QStringLiteral("false")) return false;
        bool ok = false;
        const double d = token.toDouble(&ok);
        if (ok) return d;
        fail(QStringLiteral("unsupported value '%1'").arg(token));
        return {};
    }

    static QJsonValue getPath(const QJsonValue &node, const QStringList &path, int pos) {
        if (pos >= path.size()) return node;
        const QString &seg = path.at(pos);
        if (seg.startsWith(QLatin1Char('#'))) {
            const QJsonArray arr = node.toArray();
            const int idx = seg.mid(1).toInt();
            if (idx < 0 || idx >= arr.size()) return {};
            return getPath(arr.at(idx), path, pos + 1);
        }
        if (pos == path.size() - 1 && !node.isObject()) return {};
        return getPath(node.toObject().value(seg), path, pos + 1);
    }

    static QJsonValue setPath(const QJsonValue &node, const QStringList &path, int pos, const QJsonValue &value) {
        if (pos >= path.size()) return value;
        const QString &seg = path.at(pos);
        if (seg.startsWith(QLatin1Char('#'))) {
            QJsonArray arr = node.toArray();
            const int idx = seg.mid(1).toInt();
            while (arr.size() <= idx) arr.append(QJsonObject());
            arr[idx] = setPath(arr.at(idx), path, pos + 1, value);
            return arr;
        }
        QJsonObject obj = node.toObject();
        obj[seg] = setPath(obj.value(seg), path, pos + 1, value);
        return obj;
    }

    QString s_;
    int pos_ = 0;
    QJsonObject root_;
    QStringList currentPath_;
    bool failed_ = false;
    QString err_;
};

} // namespace

QJsonObject parseMiniToml(const QByteArray &data, QString *error)
{
    Parser parser(QString::fromUtf8(data));
    QJsonObject out;
    if (!parser.parse(&out, error)) return {};
    return out;
}

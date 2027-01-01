#include "ui/pdfparser.h"

#include <QBuffer>
#include <QColor>
#include <QFile>
#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSet>
#include <QSharedPointer>
#include <QTransform>

#ifdef LAZYCODER_ZIP_SUPPORT
#include <zlib.h>
#endif

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace lazycoder {

namespace {

constexpr qint64 kMaxPdfFileBytes = 64LL * 1024 * 1024;
constexpr qint64 kMaxStreamBytes = 16LL * 1024 * 1024;
constexpr qint64 kMaxTotalInflated = 64LL * 1024 * 1024;
constexpr int kMaxParseDepth = 64;
constexpr int kMaxPages = 500;
constexpr int kMaxObjects = 100000;
constexpr int kMaxFormDepth = 8;
constexpr int kMaxRenderDim = 4096;
constexpr qint64 kMaxImagePixels = 48LL * 1000 * 1000;

bool isPdfWs(unsigned char c)
{
  return c == 0 || c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' ';
}

bool isPdfDelim(unsigned char c)
{
  return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{'
      || c == '}' || c == '/' || c == '%';
}

bool isDigit(unsigned char c) { return c >= '0' && c <= '9'; }

int hexVal(unsigned char c)
{
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

// --------------------------------------------------------------- PDF Objects

struct PdfVal {
  enum Type { Null, Bool, Number, Name, String, Array, Dict, Ref, Stream };
  Type type = Null;
  bool boolVal = false;
  double numVal = 0.0;
  QByteArray bytes; // Name (without leading '/'), String (raw bytes), or Stream raw bytes
  QVector<PdfVal> arr;
  QHash<QByteArray, PdfVal> dict;
  int objNum = 0;
  int genNum = 0;
  QSharedPointer<PdfVal> streamDict; // For Stream objects

  bool isNull() const { return type == Null; }
  bool isBool() const { return type == Bool; }
  bool isNumber() const { return type == Number; }
  bool isName() const { return type == Name; }
  bool isString() const { return type == String; }
  bool isArray() const { return type == Array; }
  bool isDict() const { return type == Dict || (type == Stream && streamDict); }
  bool isRef() const { return type == Ref; }
  bool isStream() const { return type == Stream; }

  const QHash<QByteArray, PdfVal> &asDict() const
  {
    if (type == Stream && streamDict) return streamDict->dict;
    return dict;
  }

  bool hasKey(const QByteArray &k) const { return isDict() && asDict().contains(k); }

  PdfVal value(const QByteArray &k) const
  {
    if (!isDict()) return PdfVal{};
    return asDict().value(k);
  }

  bool nameEquals(const QByteArray &expected) const { return type == Name && bytes == expected; }
};

struct RawObjSlice {
  qsizetype bodyStart = 0;
  qsizetype bodyEnd = 0;
  int genNum = 0;
};

// ------------------------------------------------------------ Lexer / Parser

class PdfLexer {
public:
  PdfLexer(const QByteArray &data, qsizetype start = 0, qsizetype end = -1)
      : data_(data), pos_(start), end_(end < 0 ? data.size() : qMin(end, data.size()))
  {
  }

  qsizetype pos() const { return pos_; }
  void setPos(qsizetype p) { pos_ = qBound<qsizetype>(0, p, end_); }
  bool atEnd() const { return pos_ >= end_; }

  void skipWsAndComments()
  {
    while (pos_ < end_) {
      const unsigned char c = static_cast<unsigned char>(data_.at(pos_));
      if (isPdfWs(c)) {
        ++pos_;
      } else if (c == '%') {
        while (pos_ < end_ && data_.at(pos_) != '\n' && data_.at(pos_) != '\r') ++pos_;
      } else {
        break;
      }
    }
  }

  QByteArray peekToken()
  {
    const qsizetype saved = pos_;
    const QByteArray tok = readWordToken();
    pos_ = saved;
    return tok;
  }

  QByteArray readWordToken()
  {
    skipWsAndComments();
    if (pos_ >= end_) return {};
    const unsigned char c = static_cast<unsigned char>(data_.at(pos_));
    if (c == '<' && pos_ + 1 < end_ && data_.at(pos_ + 1) == '<') {
      pos_ += 2;
      return QByteArrayLiteral("<<");
    }
    if (c == '>' && pos_ + 1 < end_ && data_.at(pos_ + 1) == '>') {
      pos_ += 2;
      return QByteArrayLiteral(">>");
    }
    if (isPdfDelim(c)) {
      ++pos_;
      return QByteArray(1, static_cast<char>(c));
    }
    const qsizetype start = pos_;
    while (pos_ < end_) {
      const unsigned char ch = static_cast<unsigned char>(data_.at(pos_));
      if (isPdfWs(ch) || isPdfDelim(ch)) break;
      ++pos_;
    }
    return data_.mid(start, pos_ - start);
  }

  QByteArray readName()
  {
    // Assumes leading '/' already consumed.
    QByteArray out;
    while (pos_ < end_) {
      const unsigned char ch = static_cast<unsigned char>(data_.at(pos_));
      if (isPdfWs(ch) || isPdfDelim(ch)) break;
      if (ch == '#' && pos_ + 2 < end_) {
        const int hi = hexVal(static_cast<unsigned char>(data_.at(pos_ + 1)));
        const int lo = hexVal(static_cast<unsigned char>(data_.at(pos_ + 2)));
        if (hi >= 0 && lo >= 0) {
          out.append(static_cast<char>((hi << 4) | lo));
          pos_ += 3;
          continue;
        }
      }
      out.append(static_cast<char>(ch));
      ++pos_;
    }
    return out;
  }

  QByteArray readLiteralString()
  {
    // Assumes leading '(' already consumed.
    QByteArray out;
    int depth = 1;
    while (pos_ < end_ && depth > 0) {
      const unsigned char ch = static_cast<unsigned char>(data_.at(pos_++));
      if (ch == '\\' && pos_ < end_) {
        const unsigned char next = static_cast<unsigned char>(data_.at(pos_++));
        switch (next) {
        case 'n': out.append('\n'); break;
        case 'r': out.append('\r'); break;
        case 't': out.append('\t'); break;
        case 'b': out.append('\b'); break;
        case 'f': out.append('\f'); break;
        case '(': out.append('('); break;
        case ')': out.append(')'); break;
        case '\\': out.append('\\'); break;
        case '\r':
          if (pos_ < end_ && data_.at(pos_) == '\n') ++pos_;
          break;
        case '\n': break;
        default:
          if (next >= '0' && next <= '7') {
            int val = next - '0';
            for (int k = 0; k < 2 && pos_ < end_; ++k) {
              const unsigned char d = static_cast<unsigned char>(data_.at(pos_));
              if (d >= '0' && d <= '7') {
                val = (val << 3) | (d - '0');
                ++pos_;
              } else {
                break;
              }
            }
            out.append(static_cast<char>(val & 0xff));
          } else {
            out.append(static_cast<char>(next));
          }
          break;
        }
      } else if (ch == '(') {
        ++depth;
        out.append('(');
      } else if (ch == ')') {
        --depth;
        if (depth > 0) out.append(')');
      } else if (ch == '\r') {
        if (pos_ < end_ && data_.at(pos_) == '\n') ++pos_;
        out.append('\n');
      } else {
        out.append(static_cast<char>(ch));
      }
    }
    return out;
  }

  QByteArray readHexString()
  {
    // Assumes leading '<' already consumed.
    QByteArray out;
    int firstNibble = -1;
    while (pos_ < end_) {
      const unsigned char ch = static_cast<unsigned char>(data_.at(pos_++));
      if (ch == '>') break;
      const int v = hexVal(ch);
      if (v < 0) continue;
      if (firstNibble < 0) {
        firstNibble = v;
      } else {
        out.append(static_cast<char>((firstNibble << 4) | v));
        firstNibble = -1;
      }
    }
    if (firstNibble >= 0) out.append(static_cast<char>(firstNibble << 4));
    return out;
  }

  PdfVal parseObject(int depth = 0, bool allowStream = false)
  {
    if (depth > kMaxParseDepth) return PdfVal{};
    skipWsAndComments();
    if (pos_ >= end_) return PdfVal{};

    const qsizetype startPos = pos_;
    const unsigned char c = static_cast<unsigned char>(data_.at(pos_));
    if (c == '/') {
      ++pos_;
      PdfVal v;
      v.type = PdfVal::Name;
      v.bytes = readName();
      return v;
    }
    if (c == '(') {
      ++pos_;
      PdfVal v;
      v.type = PdfVal::String;
      v.bytes = readLiteralString();
      return v;
    }
    if (c == '<') {
      if (pos_ + 1 < end_ && data_.at(pos_ + 1) == '<') {
        pos_ += 2;
        PdfVal dict;
        dict.type = PdfVal::Dict;
        int entries = 0;
        while (pos_ < end_ && entries < 4096) {
          skipWsAndComments();
          if (pos_ + 1 < end_ && data_.at(pos_) == '>' && data_.at(pos_ + 1) == '>') {
            pos_ += 2;
            break;
          }
          if (pos_ >= end_) break;
          const PdfVal key = parseObject(depth + 1, false);
          if (!key.isName()) break;
          const PdfVal val = parseObject(depth + 1, false);
          dict.dict.insert(key.bytes, val);
          ++entries;
        }
        if (allowStream) {
          const qsizetype afterDict = pos_;
          const QByteArray nextTok = readWordToken();
          if (nextTok == "stream") {
            if (pos_ < end_ && data_.at(pos_) == '\r') ++pos_;
            if (pos_ < end_ && data_.at(pos_) == '\n') ++pos_;
            const qsizetype streamStart = pos_;
            qint64 declaredLen = -1;
            const PdfVal lenVal = dict.value(QByteArrayLiteral("Length"));
            if (lenVal.isNumber() && lenVal.numVal >= 0) declaredLen = qint64(lenVal.numVal);
            qsizetype streamEnd = -1;
            if (declaredLen >= 0 && streamStart + declaredLen <= end_) {
              const qsizetype candidate = streamStart + declaredLen;
              // Verify endstream follows (allowing optional whitespace).
              qsizetype probe = candidate;
              while (probe < end_ && isPdfWs(static_cast<unsigned char>(data_.at(probe)))) ++probe;
              if (data_.mid(probe, 9) == "endstream") {
                streamEnd = candidate;
              }
            }
            if (streamEnd < 0) {
              streamEnd = data_.indexOf("endstream", streamStart);
              if (streamEnd < 0 || streamEnd > end_) streamEnd = end_;
              // Trim single trailing EOL before endstream.
              if (streamEnd > streamStart && data_.at(streamEnd - 1) == '\n') --streamEnd;
              if (streamEnd > streamStart && data_.at(streamEnd - 1) == '\r') --streamEnd;
            }
            PdfVal st;
            st.type = PdfVal::Stream;
            st.streamDict = QSharedPointer<PdfVal>::create(std::move(dict));
            const qsizetype cappedLen =
                qMin<qsizetype>(qMax<qsizetype>(0, streamEnd - streamStart), kMaxStreamBytes);
            st.bytes = data_.mid(streamStart, cappedLen);
            return st;
          }
          pos_ = afterDict;
        }
        return dict;
      }
      ++pos_;
      PdfVal v;
      v.type = PdfVal::String;
      v.bytes = readHexString();
      return v;
    }
    if (c == '[') {
      ++pos_;
      PdfVal arr;
      arr.type = PdfVal::Array;
      int items = 0;
      while (pos_ < end_ && items < 16384) {
        skipWsAndComments();
        if (pos_ >= end_) break;
        if (data_.at(pos_) == ']') {
          ++pos_;
          break;
        }
        arr.arr.append(parseObject(depth + 1, false));
        ++items;
      }
      return arr;
    }

    const QByteArray tok = readWordToken();
    if (tok.isEmpty()) return PdfVal{};
    if (tok == "true") {
      PdfVal v;
      v.type = PdfVal::Bool;
      v.boolVal = true;
      return v;
    }
    if (tok == "false") {
      PdfVal v;
      v.type = PdfVal::Bool;
      v.boolVal = false;
      return v;
    }
    if (tok == "null") return PdfVal{};

    bool ok = false;
    const double num = tok.toDouble(&ok);
    if (ok && std::isfinite(num)) {
      // Check for indirect reference "N G R".
      if (num >= 0 && std::floor(num) == num && !tok.contains('.') && !tok.contains('e')
          && !tok.contains('E')) {
        const qsizetype saved = pos_;
        const QByteArray t2 = readWordToken();
        bool ok2 = false;
        const int gen = t2.toInt(&ok2);
        if (ok2 && gen >= 0) {
          const QByteArray t3 = readWordToken();
          if (t3 == "R") {
            PdfVal ref;
            ref.type = PdfVal::Ref;
            ref.objNum = int(num);
            ref.genNum = gen;
            return ref;
          }
        }
        pos_ = saved;
      }
      PdfVal v;
      v.type = PdfVal::Number;
      v.numVal = num;
      return v;
    }

    // Fallback: avoid infinite loops on unexpected delimiter tokens.
    if (pos_ == startPos) ++pos_;
    return PdfVal{};
  }

  QByteArray readContentToken(bool *isOp)
  {
    *isOp = false;
    skipWsAndComments();
    if (pos_ >= end_) return {};
    const unsigned char c = static_cast<unsigned char>(data_.at(pos_));
    if (c == '/' || c == '(' || c == '<' || c == '[') return {};
    if (c == ']' || c == '>' || c == ')' || c == '{' || c == '}') {
      ++pos_;
      return {};
    }
    const qsizetype start = pos_;
    while (pos_ < end_) {
      const unsigned char ch = static_cast<unsigned char>(data_.at(pos_));
      if (isPdfWs(ch) || isPdfDelim(ch)) break;
      ++pos_;
    }
    *isOp = true;
    return data_.mid(start, pos_ - start);
  }

private:
  const QByteArray &data_;
  qsizetype pos_ = 0;
  qsizetype end_ = 0;
};

// ------------------------------------------------------- Stream Decoding

QByteArray decodeAsciiHex(const QByteArray &in)
{
  QByteArray out;
  out.reserve(in.size() / 2);
  int first = -1;
  for (unsigned char ch : in) {
    if (ch == '>') break;
    const int v = hexVal(ch);
    if (v < 0) continue;
    if (first < 0) {
      first = v;
    } else {
      out.append(static_cast<char>((first << 4) | v));
      first = -1;
    }
  }
  if (first >= 0) out.append(static_cast<char>(first << 4));
  return out;
}

QByteArray decodeAscii85(const QByteArray &in)
{
  QByteArray out;
  quint32 tuple = 0;
  int count = 0;
  static const quint32 pow85[4] = {85u * 85u * 85u * 85u, 85u * 85u * 85u, 85u * 85u, 85u};
  for (qsizetype i = 0; i < in.size() && out.size() < kMaxStreamBytes; ++i) {
    const unsigned char c = static_cast<unsigned char>(in.at(i));
    if (isPdfWs(c)) continue;
    if (c == '~') break;
    if (c == 'z' && count == 0) {
      out.append(4, '\0');
      continue;
    }
    if (c < '!' || c > 'u') continue;
    tuple += quint32(c - '!') * pow85[count++];
    if (count == 5) {
      out.append(static_cast<char>((tuple >> 24) & 0xff));
      out.append(static_cast<char>((tuple >> 16) & 0xff));
      out.append(static_cast<char>((tuple >> 8) & 0xff));
      out.append(static_cast<char>(tuple & 0xff));
      tuple = 0;
      count = 0;
    }
  }
  if (count > 1) {
    for (int k = count; k < 5; ++k) tuple += 84u * pow85[k];
    for (int k = 0; k < count - 1; ++k)
      out.append(static_cast<char>((tuple >> (24 - 8 * k)) & 0xff));
  }
  return out;
}

QByteArray inflateZlibBounded(const QByteArray &in, qint64 maxBytes, bool *ok)
{
  *ok = false;
#ifndef LAZYCODER_ZIP_SUPPORT
  Q_UNUSED(in)
  Q_UNUSED(maxBytes)
  return {};
#else
  if (in.isEmpty()) return {};
  auto tryInflate = [&](int windowBits) -> QByteArray {
    z_stream zs{};
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.data()));
    zs.avail_in = uInt(qMin<qsizetype>(in.size(), INT_MAX));
    if (inflateInit2(&zs, windowBits) != Z_OK) return {};
    QByteArray out;
    char buf[16384];
    int rc = Z_OK;
    while (rc == Z_OK) {
      zs.next_out = reinterpret_cast<Bytef *>(buf);
      zs.avail_out = sizeof(buf);
      rc = inflate(&zs, Z_NO_FLUSH);
      const qsizetype got = sizeof(buf) - zs.avail_out;
      if (got > 0) {
        if (out.size() + got > maxBytes) {
          inflateEnd(&zs);
          return {};
        }
        out.append(buf, got);
      }
      if (rc == Z_STREAM_END) break;
      if (rc != Z_OK) {
        inflateEnd(&zs);
        return {};
      }
    }
    inflateEnd(&zs);
    *ok = true;
    return out;
  };

  QByteArray res = tryInflate(15); // zlib wrapper
  if (*ok) return res;
  res = tryInflate(-15); // raw deflate fallback
  if (*ok) return res;
  return {};
#endif
}

int paethPredictor(int a, int b, int c)
{
  const int p = a + b - c;
  const int pa = std::abs(p - a);
  const int pb = std::abs(p - b);
  const int pc = std::abs(p - c);
  if (pa <= pb && pa <= pc) return a;
  if (pb <= pc) return b;
  return c;
}

QByteArray undoPngPredictor(const QByteArray &in, int columns, int colors, int bpc)
{
  if (columns <= 0 || colors <= 0 || bpc <= 0) return in;
  const int bpp = qMax(1, (colors * bpc + 7) / 8);
  const int rowBytes = (columns * colors * bpc + 7) / 8;
  const int stride = rowBytes + 1;
  if (stride <= 1 || in.size() < stride) return in;
  const int rows = int(in.size() / stride);
  QByteArray out;
  out.resize(rows * rowBytes);
  for (int r = 0; r < rows; ++r) {
    const unsigned char *src = reinterpret_cast<const unsigned char *>(in.constData()) + r * stride;
    unsigned char *dst = reinterpret_cast<unsigned char *>(out.data()) + r * rowBytes;
    const unsigned char *prev = (r > 0)
        ? reinterpret_cast<const unsigned char *>(out.constData()) + (r - 1) * rowBytes
        : nullptr;
    const int filter = src[0];
    for (int i = 0; i < rowBytes; ++i) {
      const int x = src[i + 1];
      const int a = (i >= bpp) ? dst[i - bpp] : 0;
      const int b = prev ? prev[i] : 0;
      const int c = (prev && i >= bpp) ? prev[i - bpp] : 0;
      int val = x;
      switch (filter) {
      case 1: val = x + a; break;
      case 2: val = x + b; break;
      case 3: val = x + ((a + b) >> 1); break;
      case 4: val = x + paethPredictor(a, b, c); break;
      default: break;
      }
      dst[i] = static_cast<unsigned char>(val & 0xff);
    }
  }
  return out;
}

// ------------------------------------------------------------- Text Encoding

QString decodePdfStringBytes(const QByteArray &raw, const QHash<quint32, QString> *toUnicode = nullptr,
                             bool twoByte = false)
{
  if (raw.isEmpty()) return {};
  // UTF-16BE BOM.
  if (raw.size() >= 2 && static_cast<unsigned char>(raw.at(0)) == 0xFE
      && static_cast<unsigned char>(raw.at(1)) == 0xFF) {
    QString out;
    for (qsizetype i = 2; i + 1 < raw.size(); i += 2) {
      const ushort ch = (ushort(static_cast<unsigned char>(raw.at(i))) << 8)
          | ushort(static_cast<unsigned char>(raw.at(i + 1)));
      out.append(QChar(ch));
    }
    return out;
  }
  if (toUnicode && !toUnicode->isEmpty()) {
    QString out;
    if (twoByte) {
      for (qsizetype i = 0; i + 1 < raw.size(); i += 2) {
        const quint32 code = (quint32(static_cast<unsigned char>(raw.at(i))) << 8)
            | quint32(static_cast<unsigned char>(raw.at(i + 1)));
        const auto it = toUnicode->constFind(code);
        if (it != toUnicode->constEnd()) out += it.value();
        else if (code >= 0x20 && code < 0x7f) out.append(QChar(code));
      }
    } else {
      for (unsigned char ch : raw) {
        const auto it = toUnicode->constFind(ch);
        if (it != toUnicode->constEnd()) out += it.value();
        else out.append(QChar::fromLatin1(static_cast<char>(ch)));
      }
    }
    return out;
  }
  // WinAnsiEncoding approximation for high bytes (common punctuation).
  QString out;
  out.reserve(raw.size());
  for (unsigned char ch : raw) {
    switch (ch) {
    case 0x80: out.append(QChar(0x20AC)); break; // €
    case 0x85: out.append(QChar(0x2026)); break; // …
    case 0x91: out.append(QChar(0x2018)); break; // ‘
    case 0x92: out.append(QChar(0x2019)); break; // ’
    case 0x93: out.append(QChar(0x201C)); break; // “
    case 0x94: out.append(QChar(0x201D)); break; // ”
    case 0x95: out.append(QChar(0x2022)); break; // •
    case 0x96: out.append(QChar(0x2013)); break; // –
    case 0x97: out.append(QChar(0x2014)); break; // —
    case 0x99: out.append(QChar(0x2122)); break; // ™
    default: out.append(QChar::fromLatin1(static_cast<char>(ch))); break;
    }
  }
  return out;
}

QString hexToUtf16String(const QByteArray &hex)
{
  QString out;
  for (qsizetype i = 0; i + 1 < hex.size(); i += 2) {
    const ushort ch = (ushort(static_cast<unsigned char>(hex.at(i))) << 8)
        | ushort(static_cast<unsigned char>(hex.at(i + 1)));
    out.append(QChar(ch));
  }
  return out;
}

struct PdfFontInfo {
  QString family = QStringLiteral("Helvetica");
  bool bold = false;
  bool italic = false;
  bool twoByte = false;
  QHash<quint32, QString> toUnicode;
};

void parseToUnicodeCMap(const QByteArray &cmap, QHash<quint32, QString> *out, bool *twoByte)
{
  const QByteArray text = cmap;
  // Parse beginbfchar ... endbfchar
  qsizetype pos = 0;
  while (true) {
    const qsizetype start = text.indexOf("beginbfchar", pos);
    if (start < 0) break;
    const qsizetype end = text.indexOf("endbfchar", start);
    if (end < 0) break;
    PdfLexer lex(text, start + 11, end);
    int count = 0;
    while (!lex.atEnd() && count < 8192) {
      const PdfVal src = lex.parseObject();
      if (!src.isString()) break;
      const PdfVal dst = lex.parseObject();
      if (!dst.isString()) break;
      if (src.bytes.size() == 2) *twoByte = true;
      quint32 code = 0;
      for (unsigned char b : src.bytes) code = (code << 8) | b;
      out->insert(code, hexToUtf16String(dst.bytes));
      ++count;
    }
    pos = end + 9;
  }
  // Parse beginbfrange ... endbfrange
  pos = 0;
  while (true) {
    const qsizetype start = text.indexOf("beginbfrange", pos);
    if (start < 0) break;
    const qsizetype end = text.indexOf("endbfrange", start);
    if (end < 0) break;
    PdfLexer lex(text, start + 12, end);
    int count = 0;
    while (!lex.atEnd() && count < 4096) {
      const PdfVal lo = lex.parseObject();
      if (!lo.isString()) break;
      const PdfVal hi = lex.parseObject();
      if (!hi.isString()) break;
      const PdfVal dst = lex.parseObject();
      if (lo.bytes.size() == 2) *twoByte = true;
      quint32 loCode = 0, hiCode = 0;
      for (unsigned char b : lo.bytes) loCode = (loCode << 8) | b;
      for (unsigned char b : hi.bytes) hiCode = (hiCode << 8) | b;
      if (hiCode < loCode || hiCode - loCode > 4096) {
        ++count;
        continue;
      }
      if (dst.isString()) {
        quint32 target = 0;
        for (unsigned char b : dst.bytes) target = (target << 8) | b;
        for (quint32 c = loCode; c <= hiCode; ++c) {
          out->insert(c, QString(QChar(ushort(target + (c - loCode)))));
        }
      } else if (dst.isArray()) {
        for (int idx = 0; idx < dst.arr.size() && loCode + quint32(idx) <= hiCode; ++idx) {
          if (dst.arr.at(idx).isString())
            out->insert(loCode + quint32(idx), hexToUtf16String(dst.arr.at(idx).bytes));
        }
      }
      ++count;
    }
    pos = end + 12;
  }
}

QFont makeQtFont(const PdfFontInfo &info, double pointSize)
{
  QFont f(info.family);
  f.setBold(info.bold);
  f.setItalic(info.italic);
  const double px = qBound(1.0, pointSize, 400.0);
  f.setPixelSize(qMax(1, qRound(px)));
  return f;
}

// ------------------------------------------------------------ Color Helpers

QColor cmykToColor(double c, double m, double y, double k)
{
  c = qBound(0.0, c, 1.0);
  m = qBound(0.0, m, 1.0);
  y = qBound(0.0, y, 1.0);
  k = qBound(0.0, k, 1.0);
  return QColor::fromRgbF((1.0 - c) * (1.0 - k), (1.0 - m) * (1.0 - k), (1.0 - y) * (1.0 - k));
}

// -------------------------------------------------------------- Page Struct

struct PdfPageEntry {
  QRectF mediaBox = QRectF(0, 0, 612, 792);
  QRectF cropBox;
  int rotate = 0;
  PdfVal contents;
  PdfVal resources;

  QRectF viewBox() const { return cropBox.isValid() && !cropBox.isEmpty() ? cropBox : mediaBox; }
  QSizeF pointSize() const
  {
    const QRectF vb = viewBox();
    const int rot = ((rotate % 360) + 360) % 360;
    if (rot == 90 || rot == 270) return QSizeF(vb.height(), vb.width());
    return QSizeF(vb.width(), vb.height());
  }
};

} // namespace

// -------------------------------------------------------------- PdfDoc::Impl

struct PdfDoc::Impl {
  QByteArray raw;
  bool valid = false;
  bool encrypted = false;
  QHash<int, RawObjSlice> objSlices;
  QHash<int, PdfVal> objCache;
  QHash<int, QPair<int, int>> objStmIndex; // objNum -> (objStmNum, indexInStream)
  PdfVal trailer;
  QVector<PdfPageEntry> pages;
  qint64 totalInflated = 0;
  mutable QHash<int, QString> textCache;

  void reset()
  {
    raw.clear();
    valid = false;
    encrypted = false;
    objSlices.clear();
    objCache.clear();
    objStmIndex.clear();
    trailer = PdfVal{};
    pages.clear();
    totalInflated = 0;
    textCache.clear();
  }

  void scanObjects()
  {
    // Linear scan for "N G obj" markers so PDFs with broken/missing xref or
    // incremental updates still load cleanly.
    const qsizetype n = raw.size();
    qsizetype i = 0;
    int found = 0;
    while (i < n && found < kMaxObjects) {
      // Find line boundary / whitespace before digit.
      while (i < n && !isDigit(static_cast<unsigned char>(raw.at(i)))) ++i;
      if (i >= n) break;
      if (i > 0 && !isPdfWs(static_cast<unsigned char>(raw.at(i - 1)))) {
        while (i < n && !isPdfWs(static_cast<unsigned char>(raw.at(i)))) ++i;
        continue;
      }
      const qsizetype numStart = i;
      while (i < n && isDigit(static_cast<unsigned char>(raw.at(i)))) ++i;
      const qsizetype numEnd = i;
      if (i >= n || !isPdfWs(static_cast<unsigned char>(raw.at(i)))) continue;
      while (i < n && isPdfWs(static_cast<unsigned char>(raw.at(i)))) ++i;
      const qsizetype genStart = i;
      while (i < n && isDigit(static_cast<unsigned char>(raw.at(i)))) ++i;
      if (i == genStart) continue;
      const qsizetype genEnd = i;
      if (i >= n || !isPdfWs(static_cast<unsigned char>(raw.at(i)))) continue;
      while (i < n && isPdfWs(static_cast<unsigned char>(raw.at(i)))) ++i;
      if (i + 3 <= n && raw.mid(i, 3) == "obj"
          && (i + 3 == n || isPdfWs(static_cast<unsigned char>(raw.at(i + 3)))
              || isPdfDelim(static_cast<unsigned char>(raw.at(i + 3))))) {
        bool ok1 = false, ok2 = false;
        const int objNum = raw.mid(numStart, numEnd - numStart).toInt(&ok1);
        const int genNum = raw.mid(genStart, genEnd - genStart).toInt(&ok2);
        const qsizetype bodyStart = i + 3;
        qsizetype bodyEnd = raw.indexOf("endobj", bodyStart);
        if (bodyEnd < 0) bodyEnd = n;
        if (ok1 && ok2 && objNum > 0) {
          // Later definitions override earlier ones (incremental updates).
          objSlices.insert(objNum, RawObjSlice{bodyStart, bodyEnd, genNum});
          ++found;
        }
        i = (bodyEnd < n) ? bodyEnd + 6 : n;
      }
    }
  }

  void parseTrailer()
  {
    // Find the last "trailer" dictionary in the file.
    qsizetype pos = raw.lastIndexOf("trailer");
    if (pos >= 0) {
      PdfLexer lex(raw, pos + 7);
      const PdfVal t = lex.parseObject(0, false);
      if (t.isDict()) {
        trailer = t;
        return;
      }
    }
    // Modern PDF 1.5+ cross-reference stream fallback: find the last /Type /XRef object.
    QVector<int> keys = objSlices.keys();
    std::sort(keys.begin(), keys.end(), std::greater<int>());
    for (int objNum : keys) {
      const PdfVal obj = getObject(objNum);
      if (obj.isStream() && obj.value(QByteArrayLiteral("Type")).nameEquals(QByteArrayLiteral("XRef"))) {
        trailer = *obj.streamDict;
        return;
      }
    }
  }

  void indexObjectStreams()
  {
    // Unpack /Type /ObjStm objects so PDF 1.5+ indirect objects resolve seamlessly.
    const QVector<int> keys = objSlices.keys();
    for (int objNum : keys) {
      const RawObjSlice slice = objSlices.value(objNum);
      const QByteArray head = raw.mid(slice.bodyStart, qMin<qsizetype>(512, slice.bodyEnd - slice.bodyStart));
      if (!head.contains("/ObjStm")) continue;
      const PdfVal stm = getObject(objNum);
      if (!stm.isStream()) continue;
      if (!stm.value(QByteArrayLiteral("Type")).nameEquals(QByteArrayLiteral("ObjStm"))) continue;
      const int nObjs = int(resolve(stm.value(QByteArrayLiteral("N"))).numVal);
      const int first = int(resolve(stm.value(QByteArrayLiteral("First"))).numVal);
      if (nObjs <= 0 || nObjs > 4096 || first < 0) continue;
      const QByteArray decoded = decodeStream(stm);
      if (first >= decoded.size()) continue;
      PdfLexer hdr(decoded, 0, first);
      QVector<QPair<int, int>> entries;
      entries.reserve(nObjs);
      for (int k = 0; k < nObjs; ++k) {
        const PdfVal id = hdr.parseObject();
        const PdfVal off = hdr.parseObject();
        if (!id.isNumber() || !off.isNumber()) break;
        entries.append({int(id.numVal), first + int(off.numVal)});
      }
      for (int k = 0; k < entries.size(); ++k) {
        const int id = entries.at(k).first;
        const qsizetype start = entries.at(k).second;
        const qsizetype end = (k + 1 < entries.size()) ? entries.at(k + 1).second : decoded.size();
        if (id > 0 && !objSlices.contains(id) && start >= 0 && start < decoded.size() && end >= start) {
          PdfLexer body(decoded, start, qMin(end, decoded.size()));
          objCache.insert(id, body.parseObject(0, false));
        }
      }
    }
  }

  PdfVal getObject(int objNum)
  {
    if (objNum <= 0) return PdfVal{};
    if (const auto it = objCache.constFind(objNum); it != objCache.constEnd()) return it.value();
    const auto sit = objSlices.constFind(objNum);
    if (sit == objSlices.constEnd()) return PdfVal{};
    PdfLexer lex(raw, sit->bodyStart, sit->bodyEnd);
    const PdfVal obj = lex.parseObject(0, true);
    if (objCache.size() < 20000) objCache.insert(objNum, obj);
    return obj;
  }

  PdfVal resolve(const PdfVal &val, int depth = 0)
  {
    if (depth > 16 || !val.isRef()) return val;
    return resolve(getObject(val.objNum), depth + 1);
  }

  QByteArray decodeStream(const PdfVal &stm)
  {
    if (!stm.isStream()) return {};
    QByteArray data = stm.bytes;
    const PdfVal filterVal = resolve(stm.value(QByteArrayLiteral("Filter")));
    const PdfVal paramsVal = resolve(stm.value(QByteArrayLiteral("DecodeParms")));

    QVector<QByteArray> filters;
    if (filterVal.isName()) filters.append(filterVal.bytes);
    else if (filterVal.isArray()) {
      for (const PdfVal &f : filterVal.arr) {
        const PdfVal rf = resolve(f);
        if (rf.isName()) filters.append(rf.bytes);
      }
    }

    for (int i = 0; i < filters.size(); ++i) {
      const QByteArray &flt = filters.at(i);
      if (flt == "FlateDecode" || flt == "Fl") {
        const qint64 budget = qMin<qint64>(kMaxStreamBytes, kMaxTotalInflated - totalInflated);
        if (budget <= 0) return {};
        bool ok = false;
        QByteArray dec = inflateZlibBounded(data, budget, &ok);
        if (!ok) return {};
        totalInflated += dec.size();
        PdfVal p;
        if (paramsVal.isDict()) p = paramsVal;
        else if (paramsVal.isArray() && i < paramsVal.arr.size()) p = resolve(paramsVal.arr.at(i));
        if (p.isDict()) {
          const int predictor = int(resolve(p.value(QByteArrayLiteral("Predictor"))).numVal);
          if (predictor >= 10) {
            const int cols = qMax(1, int(resolve(p.value(QByteArrayLiteral("Columns"))).numVal));
            const int colors = p.hasKey(QByteArrayLiteral("Colors"))
                ? qMax(1, int(resolve(p.value(QByteArrayLiteral("Colors"))).numVal))
                : 1;
            const int bpc = p.hasKey(QByteArrayLiteral("BitsPerComponent"))
                ? qMax(1, int(resolve(p.value(QByteArrayLiteral("BitsPerComponent"))).numVal))
                : 8;
            dec = undoPngPredictor(dec, cols, colors, bpc);
          }
        }
        data = std::move(dec);
      } else if (flt == "ASCIIHexDecode" || flt == "AHx") {
        data = decodeAsciiHex(data);
      } else if (flt == "ASCII85Decode" || flt == "A85") {
        data = decodeAscii85(data);
      } else if (flt == "DCTDecode" || flt == "DCT") {
        // Leave JPEG bytes intact for QImage decoding.
        break;
      } else {
        // Unsupported filter (e.g., LZWDecode, JBIG2Decode, CCITTFaxDecode).
        return {};
      }
    }
    return data;
  }

  QRectF parseBox(const PdfVal &val, const QRectF &fallback)
  {
    const PdfVal arr = resolve(val);
    if (!arr.isArray() || arr.arr.size() < 4) return fallback;
    const double x1 = resolve(arr.arr.at(0)).numVal;
    const double y1 = resolve(arr.arr.at(1)).numVal;
    const double x2 = resolve(arr.arr.at(2)).numVal;
    const double y2 = resolve(arr.arr.at(3)).numVal;
    if (!std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(x2) || !std::isfinite(y2))
      return fallback;
    const double left = qMin(x1, x2);
    const double bottom = qMin(y1, y2);
    const double w = qAbs(x2 - x1);
    const double h = qAbs(y2 - y1);
    if (w <= 0.1 || h <= 0.1) return fallback;
    return QRectF(left, bottom, w, h);
  }

  PdfVal mergeResources(const PdfVal &parentRes, const PdfVal &childRes)
  {
    const PdfVal pr = resolve(parentRes);
    const PdfVal cr = resolve(childRes);
    if (!pr.isDict()) return cr;
    if (!cr.isDict()) return pr;
    PdfVal out = pr;
    for (auto it = cr.asDict().constBegin(); it != cr.asDict().constEnd(); ++it) {
      const QByteArray &key = it.key();
      const PdfVal pv = resolve(pr.value(key));
      const PdfVal cv = resolve(it.value());
      if (pv.isDict() && cv.isDict()) {
        PdfVal merged = pv;
        for (auto cit = cv.asDict().constBegin(); cit != cv.asDict().constEnd(); ++cit)
          merged.dict.insert(cit.key(), cit.value());
        out.dict.insert(key, merged);
      } else {
        out.dict.insert(key, it.value());
      }
    }
    return out;
  }

  void collectPages(const PdfVal &nodeRef, const QRectF &mediaBox, const QRectF &cropBox,
                    int rotate, const PdfVal &resources, QSet<int> &visited, int depth)
  {
    if (depth > 32 || pages.size() >= kMaxPages) return;
    if (nodeRef.isRef()) {
      if (visited.contains(nodeRef.objNum)) return;
      visited.insert(nodeRef.objNum);
    }
    const PdfVal node = resolve(nodeRef);
    if (!node.isDict()) return;
    const QRectF mb = node.hasKey(QByteArrayLiteral("MediaBox"))
        ? parseBox(node.value(QByteArrayLiteral("MediaBox")), mediaBox)
        : mediaBox;
    const QRectF cb = node.hasKey(QByteArrayLiteral("CropBox"))
        ? parseBox(node.value(QByteArrayLiteral("CropBox")), cropBox)
        : cropBox;
    const int rot = node.hasKey(QByteArrayLiteral("Rotate"))
        ? int(resolve(node.value(QByteArrayLiteral("Rotate"))).numVal)
        : rotate;
    const PdfVal res = node.hasKey(QByteArrayLiteral("Resources"))
        ? mergeResources(resources, node.value(QByteArrayLiteral("Resources")))
        : resources;

    const PdfVal type = resolve(node.value(QByteArrayLiteral("Type")));
    if (type.nameEquals(QByteArrayLiteral("Pages")) || node.hasKey(QByteArrayLiteral("Kids"))) {
      const PdfVal kids = resolve(node.value(QByteArrayLiteral("Kids")));
      if (kids.isArray()) {
        for (const PdfVal &kid : kids.arr) {
          if (pages.size() >= kMaxPages) break;
          collectPages(kid, mb, cb, rot, res, visited, depth + 1);
        }
      }
    } else if (type.nameEquals(QByteArrayLiteral("Page")) || node.hasKey(QByteArrayLiteral("Contents"))) {
      PdfPageEntry entry;
      entry.mediaBox = mb;
      entry.cropBox = cb;
      entry.rotate = rot;
      entry.resources = res;
      entry.contents = node.value(QByteArrayLiteral("Contents"));
      pages.append(entry);
    }
  }

  QByteArray gatherContents(const PdfVal &contentsRef)
  {
    const PdfVal c = resolve(contentsRef);
    if (c.isStream()) return decodeStream(c);
    if (c.isArray()) {
      QByteArray out;
      for (const PdfVal &item : c.arr) {
        const PdfVal s = resolve(item);
        if (s.isStream()) {
          const QByteArray part = decodeStream(s);
          if (out.size() + part.size() > kMaxStreamBytes) break;
          out.append(part);
          out.append('\n');
        }
      }
      return out;
    }
    return {};
  }

  PdfFontInfo resolveFont(const PdfVal &resources, const QByteArray &fontName,
                          QHash<QByteArray, PdfFontInfo> &cache)
  {
    if (const auto it = cache.constFind(fontName); it != cache.constEnd()) return it.value();
    PdfFontInfo info;
    const PdfVal res = resolve(resources);
    const PdfVal fonts = res.isDict() ? resolve(res.value(QByteArrayLiteral("Font"))) : PdfVal{};
    const PdfVal fontDict = fonts.isDict() ? resolve(fonts.value(fontName)) : PdfVal{};
    if (fontDict.isDict()) {
      const QByteArray base = resolve(fontDict.value(QByteArrayLiteral("BaseFont"))).bytes;
      const QByteArray lower = base.toLower();
      if (lower.contains("courier") || lower.contains("mono") || lower.contains("consolas")
          || lower.contains("menlo")) {
        info.family = QStringLiteral("Courier New");
      } else if (lower.contains("times") || lower.contains("serif") || lower.contains("georgia")
                 || lower.contains("garamond") || lower.contains("palatino")) {
        info.family = QStringLiteral("Times New Roman");
      } else {
        info.family = QStringLiteral("Helvetica");
      }
      info.bold = lower.contains("bold") || lower.contains("black") || lower.contains("heavy")
          || lower.contains("semibold") || lower.contains("demi");
      info.italic = lower.contains("italic") || lower.contains("oblique");
      const PdfVal subtype = resolve(fontDict.value(QByteArrayLiteral("Subtype")));
      if (subtype.nameEquals(QByteArrayLiteral("Type0"))) info.twoByte = true;
      const PdfVal toUni = resolve(fontDict.value(QByteArrayLiteral("ToUnicode")));
      if (toUni.isStream()) {
        const QByteArray cmap = decodeStream(toUni);
        parseToUnicodeCMap(cmap, &info.toUnicode, &info.twoByte);
      }
    }
    cache.insert(fontName, info);
    return info;
  }

  QImage decodeImageXObject(const PdfVal &xobj)
  {
    if (!xobj.isStream()) return {};
    const int w = int(resolve(xobj.value(QByteArrayLiteral("Width"))).numVal);
    const int h = int(resolve(xobj.value(QByteArrayLiteral("Height"))).numVal);
    if (w <= 0 || h <= 0 || qint64(w) * qint64(h) > kMaxImagePixels) return {};

    // Check if the stream is JPEG (DCTDecode).
    const PdfVal filterVal = resolve(xobj.value(QByteArrayLiteral("Filter")));
    const bool isJpeg = filterVal.nameEquals(QByteArrayLiteral("DCTDecode"))
        || filterVal.nameEquals(QByteArrayLiteral("DCT"))
        || (filterVal.isArray() && !filterVal.arr.isEmpty()
            && resolve(filterVal.arr.last()).nameEquals(QByteArrayLiteral("DCTDecode")));
    if (isJpeg) {
      QByteArray jpeg = xobj.bytes;
      if (filterVal.isArray() && filterVal.arr.size() > 1) {
        // Peel off preceding filters (e.g. ASCII85Decode before DCTDecode).
        for (int i = 0; i < filterVal.arr.size() - 1; ++i) {
          const QByteArray flt = resolve(filterVal.arr.at(i)).bytes;
          if (flt == "ASCIIHexDecode" || flt == "AHx") jpeg = decodeAsciiHex(jpeg);
          else if (flt == "ASCII85Decode" || flt == "A85") jpeg = decodeAscii85(jpeg);
          else if (flt == "FlateDecode" || flt == "Fl") {
            bool ok = false;
            jpeg = inflateZlibBounded(jpeg, kMaxStreamBytes, &ok);
            if (!ok) return {};
          }
        }
      }
      QBuffer buf;
      buf.setData(jpeg);
      buf.open(QIODevice::ReadOnly);
      QImageReader reader(&buf);
      const QSize sz = reader.size();
      if (sz.isValid() && qint64(sz.width()) * qint64(sz.height()) > kMaxImagePixels) return {};
      if (sz.isValid() && qMax(sz.width(), sz.height()) > kMaxRenderDim)
        reader.setScaledSize(sz.scaled(kMaxRenderDim, kMaxRenderDim, Qt::KeepAspectRatio));
      return reader.read();
    }

    const QByteArray pixels = decodeStream(xobj);
    if (pixels.isEmpty()) return {};
    const int bpc = xobj.hasKey(QByteArrayLiteral("BitsPerComponent"))
        ? int(resolve(xobj.value(QByteArrayLiteral("BitsPerComponent"))).numVal)
        : 8;
    if (bpc != 8) return {};

    PdfVal cs = resolve(xobj.value(QByteArrayLiteral("ColorSpace")));
    QByteArray csName;
    if (cs.isName()) csName = cs.bytes;
    else if (cs.isArray() && !cs.arr.isEmpty()) csName = resolve(cs.arr.first()).bytes;

    if (csName == "DeviceGray" || csName == "G") {
      if (pixels.size() < qsizetype(w) * h) return {};
      QImage img(w, h, QImage::Format_Grayscale8);
      for (int y = 0; y < h; ++y)
        std::memcpy(img.scanLine(y), pixels.constData() + qsizetype(y) * w, size_t(w));
      return img;
    }
    if (csName == "DeviceRGB" || csName == "RGB" || csName.isEmpty()) {
      const qsizetype stride = qsizetype(w) * 3;
      if (pixels.size() < stride * h) return {};
      QImage img(w, h, QImage::Format_RGB888);
      for (int y = 0; y < h; ++y)
        std::memcpy(img.scanLine(y), pixels.constData() + qsizetype(y) * stride, size_t(stride));
      return img;
    }
    if (csName == "DeviceCMYK" || csName == "CMYK") {
      const qsizetype stride = qsizetype(w) * 4;
      if (pixels.size() < stride * h) return {};
      QImage img(w, h, QImage::Format_RGB32);
      for (int y = 0; y < h; ++y) {
        const unsigned char *s = reinterpret_cast<const unsigned char *>(pixels.constData()) + y * stride;
        QRgb *dst = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
          const double c = s[x * 4] / 255.0;
          const double m = s[x * 4 + 1] / 255.0;
          const double yy = s[x * 4 + 2] / 255.0;
          const double k = s[x * 4 + 3] / 255.0;
          dst[x] = cmykToColor(c, m, yy, k).rgb();
        }
      }
      return img;
    }
    return {};
  }

  struct GState {
    QTransform ctm;
    QColor fillColor = Qt::black;
    QColor strokeColor = Qt::black;
    double lineWidth = 1.0;
    QByteArray fontName;
    double fontSize = 12.0;
    double charSpace = 0.0;
    double wordSpace = 0.0;
    double hScale = 100.0;
    double leading = 0.0;
    double textRise = 0.0;
    int textRenderMode = 0;
  };

  void executeStream(const QByteArray &content, const PdfVal &resources, QPainter *painter,
                     QString *textOut, int formDepth)
  {
    if (content.isEmpty() || formDepth > kMaxFormDepth) return;
    PdfLexer lex(content);
    QVector<PdfVal> stack;
    QVector<GState> gstack;
    GState gs;
    QTransform textMatrix;
    QTransform lineMatrix;
    bool inText = false;
    QPainterPath path;
    bool hasCurrentPoint = false;
    QPointF currentPoint;
    QHash<QByteArray, PdfFontInfo> fontCache;
    int opsExecuted = 0;
    constexpr int kMaxOps = 250000;

    auto drawTextBytes = [&](const QByteArray &rawBytes) {
      const PdfFontInfo fInfo = resolveFont(resources, gs.fontName, fontCache);
      const QString text = decodePdfStringBytes(rawBytes, &fInfo.toUnicode, fInfo.twoByte);
      if (textOut && !text.isEmpty()) *textOut += text;

      const double effectiveFontSize = qMax(0.1, qAbs(gs.fontSize));
      // Use a scaled font so tiny PDF text coordinates render crisply.
      constexpr double kFontOversample = 4.0;
      const QFont font = makeQtFont(fInfo, effectiveFontSize * kFontOversample);
      const QFontMetricsF fm(font);
      const double advance = fm.horizontalAdvance(text) / kFontOversample;

      if (painter && !text.isEmpty() && gs.textRenderMode != 3) {
        painter->save();
        // Compose PDF CTM * TextMatrix, then flip Y locally so Qt draws text upright.
        const QTransform combined = textMatrix * gs.ctm;
        painter->setTransform(combined, true);
        painter->scale(gs.hScale / 100.0 / kFontOversample, -1.0 / kFontOversample);
        if (gs.textRise != 0.0) painter->translate(0.0, -gs.textRise * kFontOversample);
        painter->setFont(font);
        painter->setPen(gs.textRenderMode == 1 ? gs.strokeColor : gs.fillColor);
        painter->drawText(QPointF(0.0, 0.0), text);
        painter->restore();
      }
      // Advance text matrix horizontally by the estimated width.
      const double dx = advance * (gs.hScale / 100.0) + gs.charSpace * text.size();
      textMatrix = QTransform::fromTranslate(dx, 0.0) * textMatrix;
    };

    auto popNum = [&](double fallback = 0.0) -> double {
      if (stack.isEmpty()) return fallback;
      const PdfVal v = stack.takeLast();
      return v.isNumber() ? v.numVal : fallback;
    };

    while (!lex.atEnd() && ++opsExecuted < kMaxOps) {
      lex.skipWsAndComments();
      if (lex.atEnd()) break;
      const unsigned char ch = static_cast<unsigned char>(content.at(lex.pos()));
      if (ch == '/' || ch == '(' || ch == '<' || ch == '[') {
        if (stack.size() < 256) stack.append(lex.parseObject(0, false));
        else lex.parseObject(0, false);
        continue;
      }
      bool isOp = false;
      const QByteArray tok = lex.readContentToken(&isOp);
      if (!isOp || tok.isEmpty()) continue;

      // Check if token is a numeric literal.
      bool isNum = false;
      const double num = tok.toDouble(&isNum);
      if (isNum && std::isfinite(num)) {
        PdfVal v;
        v.type = PdfVal::Number;
        v.numVal = num;
        if (stack.size() < 256) stack.append(v);
        continue;
      }
      if (tok == "true" || tok == "false") {
        PdfVal v;
        v.type = PdfVal::Bool;
        v.boolVal = (tok == "true");
        if (stack.size() < 256) stack.append(v);
        continue;
      }
      if (tok == "null") {
        if (stack.size() < 256) stack.append(PdfVal{});
        continue;
      }

      // Graphics state operators.
      if (tok == "q") {
        if (gstack.size() < 64) gstack.append(gs);
      } else if (tok == "Q") {
        if (!gstack.isEmpty()) gs = gstack.takeLast();
      } else if (tok == "cm" && stack.size() >= 6) {
        const double f = popNum();
        const double e = popNum();
        const double d = popNum();
        const double c = popNum();
        const double b = popNum();
        const double a = popNum();
        QTransform t(a, b, c, d, e, f);
        gs.ctm = t * gs.ctm;
      } else if (tok == "w" && !stack.isEmpty()) {
        gs.lineWidth = qMax(0.0, popNum(1.0));
      } else if (tok == "rg" && stack.size() >= 3) {
        const double b = popNum();
        const double g = popNum();
        const double r = popNum();
        gs.fillColor = QColor::fromRgbF(qBound(0.0, r, 1.0), qBound(0.0, g, 1.0), qBound(0.0, b, 1.0));
      } else if (tok == "RG" && stack.size() >= 3) {
        const double b = popNum();
        const double g = popNum();
        const double r = popNum();
        gs.strokeColor = QColor::fromRgbF(qBound(0.0, r, 1.0), qBound(0.0, g, 1.0), qBound(0.0, b, 1.0));
      } else if (tok == "g" && !stack.isEmpty()) {
        const double g = qBound(0.0, popNum(), 1.0);
        gs.fillColor = QColor::fromRgbF(g, g, g);
      } else if (tok == "G" && !stack.isEmpty()) {
        const double g = qBound(0.0, popNum(), 1.0);
        gs.strokeColor = QColor::fromRgbF(g, g, g);
      } else if (tok == "k" && stack.size() >= 4) {
        const double k = popNum();
        const double y = popNum();
        const double m = popNum();
        const double c = popNum();
        gs.fillColor = cmykToColor(c, m, y, k);
      } else if (tok == "K" && stack.size() >= 4) {
        const double k = popNum();
        const double y = popNum();
        const double m = popNum();
        const double c = popNum();
        gs.strokeColor = cmykToColor(c, m, y, k);
      } else if ((tok == "sc" || tok == "scn") && !stack.isEmpty()) {
        if (stack.size() >= 3 && stack.at(stack.size() - 1).isNumber()
            && stack.at(stack.size() - 2).isNumber() && stack.at(stack.size() - 3).isNumber()) {
          const double b = popNum();
          const double g = popNum();
          const double r = popNum();
          gs.fillColor = QColor::fromRgbF(qBound(0.0, r, 1.0), qBound(0.0, g, 1.0), qBound(0.0, b, 1.0));
        } else if (stack.last().isNumber()) {
          const double g = qBound(0.0, popNum(), 1.0);
          gs.fillColor = QColor::fromRgbF(g, g, g);
        }
      } else if ((tok == "SC" || tok == "SCN") && !stack.isEmpty()) {
        if (stack.size() >= 3 && stack.at(stack.size() - 1).isNumber()
            && stack.at(stack.size() - 2).isNumber() && stack.at(stack.size() - 3).isNumber()) {
          const double b = popNum();
          const double g = popNum();
          const double r = popNum();
          gs.strokeColor = QColor::fromRgbF(qBound(0.0, r, 1.0), qBound(0.0, g, 1.0), qBound(0.0, b, 1.0));
        } else if (stack.last().isNumber()) {
          const double g = qBound(0.0, popNum(), 1.0);
          gs.strokeColor = QColor::fromRgbF(g, g, g);
        }
      }
      // Path construction operators.
      else if (tok == "m" && stack.size() >= 2) {
        const double y = popNum();
        const double x = popNum();
        path.moveTo(x, y);
        currentPoint = QPointF(x, y);
        hasCurrentPoint = true;
      } else if (tok == "l" && stack.size() >= 2) {
        const double y = popNum();
        const double x = popNum();
        if (hasCurrentPoint) path.lineTo(x, y);
        else path.moveTo(x, y);
        currentPoint = QPointF(x, y);
        hasCurrentPoint = true;
      } else if (tok == "c" && stack.size() >= 6) {
        const double y3 = popNum();
        const double x3 = popNum();
        const double y2 = popNum();
        const double x2 = popNum();
        const double y1 = popNum();
        const double x1 = popNum();
        path.cubicTo(x1, y1, x2, y2, x3, y3);
        currentPoint = QPointF(x3, y3);
        hasCurrentPoint = true;
      } else if (tok == "v" && stack.size() >= 4) {
        const double y3 = popNum();
        const double x3 = popNum();
        const double y2 = popNum();
        const double x2 = popNum();
        path.cubicTo(currentPoint.x(), currentPoint.y(), x2, y2, x3, y3);
        currentPoint = QPointF(x3, y3);
        hasCurrentPoint = true;
      } else if (tok == "y" && stack.size() >= 4) {
        const double y3 = popNum();
        const double x3 = popNum();
        const double y1 = popNum();
        const double x1 = popNum();
        path.cubicTo(x1, y1, x3, y3, x3, y3);
        currentPoint = QPointF(x3, y3);
        hasCurrentPoint = true;
      } else if (tok == "h") {
        path.closeSubpath();
      } else if (tok == "re" && stack.size() >= 4) {
        const double h = popNum();
        const double w = popNum();
        const double y = popNum();
        const double x = popNum();
        path.addRect(x, y, w, h);
        currentPoint = QPointF(x, y);
        hasCurrentPoint = true;
      }
      // Path painting operators.
      else if (tok == "S" || tok == "s" || tok == "f" || tok == "F" || tok == "f*"
               || tok == "B" || tok == "B*" || tok == "b" || tok == "b*" || tok == "n") {
        if (tok == "s" || tok == "b" || tok == "b*") path.closeSubpath();
        if (painter && tok != "n" && !path.isEmpty()) {
          painter->save();
          painter->setTransform(gs.ctm, true);
          const bool doFill = (tok == "f" || tok == "F" || tok == "f*" || tok == "B"
                               || tok == "B*" || tok == "b" || tok == "b*");
          const bool doStroke = (tok == "S" || tok == "s" || tok == "B" || tok == "B*"
                                 || tok == "b" || tok == "b*");
          if (tok == "f*" || tok == "B*" || tok == "b*") path.setFillRule(Qt::OddEvenFill);
          else path.setFillRule(Qt::WindingFill);
          if (doFill) painter->fillPath(path, gs.fillColor);
          if (doStroke) {
            QPen pen(gs.strokeColor, qMax(0.25, gs.lineWidth));
            painter->setPen(pen);
            painter->setBrush(Qt::NoBrush);
            painter->drawPath(path);
          }
          painter->restore();
        }
        path = QPainterPath{};
        hasCurrentPoint = false;
      }
      // Text operators.
      else if (tok == "BT") {
        inText = true;
        textMatrix = QTransform{};
        lineMatrix = QTransform{};
      } else if (tok == "ET") {
        inText = false;
        if (textOut && !textOut->isEmpty() && !textOut->endsWith(QLatin1Char('\n')))
          textOut->append(QLatin1Char('\n'));
      } else if (tok == "Tf" && stack.size() >= 2) {
        const double sz = popNum(12.0);
        const PdfVal fn = stack.takeLast();
        gs.fontSize = sz;
        if (fn.isName()) gs.fontName = fn.bytes;
      } else if (tok == "Tc" && !stack.isEmpty()) {
        gs.charSpace = popNum();
      } else if (tok == "Tw" && !stack.isEmpty()) {
        gs.wordSpace = popNum();
      } else if (tok == "Tz" && !stack.isEmpty()) {
        gs.hScale = qBound(1.0, popNum(100.0), 1000.0);
      } else if (tok == "TL" && !stack.isEmpty()) {
        gs.leading = popNum();
      } else if (tok == "Tr" && !stack.isEmpty()) {
        gs.textRenderMode = int(popNum());
      } else if (tok == "Ts" && !stack.isEmpty()) {
        gs.textRise = popNum();
      } else if (tok == "Td" && stack.size() >= 2) {
        const double ty = popNum();
        const double tx = popNum();
        lineMatrix = QTransform::fromTranslate(tx, ty) * lineMatrix;
        textMatrix = lineMatrix;
        if (textOut && qAbs(ty) > 1.0 && !textOut->isEmpty()
            && !textOut->endsWith(QLatin1Char('\n'))) {
          textOut->append(QLatin1Char('\n'));
        }
      } else if (tok == "TD" && stack.size() >= 2) {
        const double ty = popNum();
        const double tx = popNum();
        gs.leading = -ty;
        lineMatrix = QTransform::fromTranslate(tx, ty) * lineMatrix;
        textMatrix = lineMatrix;
        if (textOut && qAbs(ty) > 1.0 && !textOut->isEmpty()
            && !textOut->endsWith(QLatin1Char('\n'))) {
          textOut->append(QLatin1Char('\n'));
        }
      } else if (tok == "Tm" && stack.size() >= 6) {
        const double f = popNum();
        const double e = popNum();
        const double d = popNum();
        const double c = popNum();
        const double b = popNum();
        const double a = popNum();
        textMatrix = QTransform(a, b, c, d, e, f);
        lineMatrix = textMatrix;
      } else if (tok == "T*") {
        lineMatrix = QTransform::fromTranslate(0.0, -gs.leading) * lineMatrix;
        textMatrix = lineMatrix;
        if (textOut && !textOut->isEmpty() && !textOut->endsWith(QLatin1Char('\n')))
          textOut->append(QLatin1Char('\n'));
      } else if (tok == "Tj" && !stack.isEmpty()) {
        const PdfVal s = stack.takeLast();
        if (s.isString() && inText) drawTextBytes(s.bytes);
      } else if (tok == "TJ" && !stack.isEmpty()) {
        const PdfVal arr = stack.takeLast();
        if (arr.isArray() && inText) {
          for (const PdfVal &item : arr.arr) {
            if (item.isString()) {
              drawTextBytes(item.bytes);
            } else if (item.isNumber()) {
              // Negative values move right (space); large negative values represent word spaces.
              const double adj = -item.numVal / 1000.0 * gs.fontSize;
              if (item.numVal < -180.0 && textOut && !textOut->endsWith(QLatin1Char(' ')))
                textOut->append(QLatin1Char(' '));
              textMatrix = QTransform::fromTranslate(adj * (gs.hScale / 100.0), 0.0) * textMatrix;
            }
          }
        }
      } else if (tok == "'" && !stack.isEmpty()) {
        const PdfVal s = stack.takeLast();
        lineMatrix = QTransform::fromTranslate(0.0, -gs.leading) * lineMatrix;
        textMatrix = lineMatrix;
        if (textOut && !textOut->isEmpty() && !textOut->endsWith(QLatin1Char('\n')))
          textOut->append(QLatin1Char('\n'));
        if (s.isString() && inText) drawTextBytes(s.bytes);
      } else if (tok == "\"" && stack.size() >= 3) {
        const PdfVal s = stack.takeLast();
        gs.charSpace = popNum();
        gs.wordSpace = popNum();
        lineMatrix = QTransform::fromTranslate(0.0, -gs.leading) * lineMatrix;
        textMatrix = lineMatrix;
        if (textOut && !textOut->isEmpty() && !textOut->endsWith(QLatin1Char('\n')))
          textOut->append(QLatin1Char('\n'));
        if (s.isString() && inText) drawTextBytes(s.bytes);
      }
      // XObject invocation (images and forms).
      else if (tok == "Do" && !stack.isEmpty()) {
        const PdfVal nameVal = stack.takeLast();
        if (!nameVal.isName()) {
          stack.clear();
          continue;
        }
        const PdfVal res = resolve(resources);
        const PdfVal xobjs = res.isDict() ? resolve(res.value(QByteArrayLiteral("XObject"))) : PdfVal{};
        const PdfVal xobj = xobjs.isDict() ? resolve(xobjs.value(nameVal.bytes)) : PdfVal{};
        if (xobj.isStream()) {
          const PdfVal subtype = resolve(xobj.value(QByteArrayLiteral("Subtype")));
          if (subtype.nameEquals(QByteArrayLiteral("Image")) && painter) {
            const QImage img = decodeImageXObject(xobj);
            if (!img.isNull()) {
              painter->save();
              painter->setTransform(gs.ctm, true);
              // PDF image occupies unit square [0,0]..[1,1] with bottom-up Y.
              painter->translate(0.0, 1.0);
              painter->scale(1.0, -1.0);
              painter->drawImage(QRectF(0.0, 0.0, 1.0, 1.0), img);
              painter->restore();
            }
          } else if (subtype.nameEquals(QByteArrayLiteral("Form"))) {
            const QByteArray formBytes = decodeStream(xobj);
            const PdfVal formRes = xobj.hasKey(QByteArrayLiteral("Resources"))
                ? mergeResources(resources, xobj.value(QByteArrayLiteral("Resources")))
                : resources;
            if (painter) painter->save();
            const GState savedGs = gs;
            const PdfVal mat = resolve(xobj.value(QByteArrayLiteral("Matrix")));
            if (mat.isArray() && mat.arr.size() >= 6) {
              QTransform fm(resolve(mat.arr[0]).numVal, resolve(mat.arr[1]).numVal,
                            resolve(mat.arr[2]).numVal, resolve(mat.arr[3]).numVal,
                            resolve(mat.arr[4]).numVal, resolve(mat.arr[5]).numVal);
              gs.ctm = fm * gs.ctm;
            }
            executeStream(formBytes, formRes, painter, textOut, formDepth + 1);
            gs = savedGs;
            if (painter) painter->restore();
          }
        }
      }
      // Clear operand stack on action operators.
      stack.clear();
    }
  }
};

// ------------------------------------------------------------------- PdfDoc

PdfDoc::PdfDoc() : d(new Impl) {}
PdfDoc::~PdfDoc() { delete d; }

PdfDoc::PdfDoc(PdfDoc &&other) noexcept : d(other.d) { other.d = nullptr; }

PdfDoc &PdfDoc::operator=(PdfDoc &&other) noexcept
{
  if (this != &other) {
    delete d;
    d = other.d;
    other.d = nullptr;
  }
  return *this;
}

bool PdfDoc::bytesLookEncrypted(const QByteArray &bytes)
{
  if (bytes.isEmpty()) return false;
  const qsizetype headLen = qMin<qsizetype>(4096, bytes.size());
  if (bytes.left(headLen).contains("/Encrypt")) return true;
  if (bytes.size() > 4096 && bytes.right(4096).contains("/Encrypt")) return true;
  return false;
}

bool PdfDoc::fileLooksEncrypted(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return false;
  const qint64 total = file.size();
  const QByteArray head = file.read(4096);
  if (head.contains("/Encrypt")) return true;
  if (total > 4096 && file.seek(qMax<qint64>(0, total - 4096)))
    return file.readAll().contains("/Encrypt");
  return false;
}

bool PdfDoc::load(const QString &path, QString *error)
{
  if (error) error->clear();
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error) *error = QStringLiteral("Could not open this PDF.");
    return false;
  }
  if (file.size() > kMaxPdfFileBytes) {
    if (error) *error = QStringLiteral("This PDF is too large to preview built-in.");
    return false;
  }
  return loadBytes(file.readAll(), error);
}

bool PdfDoc::loadBytes(const QByteArray &data, QString *error)
{
  if (error) error->clear();
  d->reset();
  if (data.size() < 8) {
    if (error) *error = QStringLiteral("Could not open this PDF.");
    return false;
  }
  const qsizetype magic = data.left(1024).indexOf("%PDF-");
  if (magic < 0) {
    if (error) *error = QStringLiteral("Could not open this PDF.");
    return false;
  }
  if (bytesLookEncrypted(data)) {
    d->encrypted = true;
    if (error) {
      *error = QStringLiteral("This PDF is password-protected. Open it externally to enter "
                              "the password.");
    }
    return false;
  }
  d->raw = data;
  d->scanObjects();
  d->parseTrailer();
  if (d->trailer.hasKey(QByteArrayLiteral("Encrypt"))) {
    d->encrypted = true;
    if (error) {
      *error = QStringLiteral("This PDF is password-protected. Open it externally to enter "
                              "the password.");
    }
    return false;
  }
  d->indexObjectStreams();

  const PdfVal rootRef = d->trailer.value(QByteArrayLiteral("Root"));
  PdfVal root = d->resolve(rootRef);
  if (!root.isDict()) {
    // Fallback: search for /Type /Catalog directly.
    for (auto it = d->objSlices.constBegin(); it != d->objSlices.constEnd(); ++it) {
      const PdfVal obj = d->getObject(it.key());
      if (obj.isDict() && obj.value(QByteArrayLiteral("Type")).nameEquals(QByteArrayLiteral("Catalog"))) {
        root = obj;
        break;
      }
    }
  }
  if (!root.isDict()) {
    if (error) *error = QStringLiteral("Could not open this PDF.");
    return false;
  }
  const PdfVal pagesRef = root.value(QByteArrayLiteral("Pages"));
  QSet<int> visited;
  d->collectPages(pagesRef, QRectF(0, 0, 612, 792), QRectF(), 0, PdfVal{}, visited, 0);
  if (d->pages.isEmpty()) {
    if (error) *error = QStringLiteral("Could not open this PDF.");
    return false;
  }
  d->valid = true;
  return true;
}

bool PdfDoc::isValid() const { return d && d->valid; }
bool PdfDoc::isEncrypted() const { return d && d->encrypted; }
int PdfDoc::pageCount() const { return d ? int(d->pages.size()) : 0; }

QSizeF PdfDoc::pagePointSize(int pageIndex) const
{
  if (!d || !d->valid || pageIndex < 0 || pageIndex >= d->pages.size()) return QSizeF(612, 792);
  return d->pages.at(pageIndex).pointSize();
}

QString PdfDoc::pageText(int pageIndex) const
{
  if (!d || !d->valid || pageIndex < 0 || pageIndex >= d->pages.size()) return {};
  if (const auto it = d->textCache.constFind(pageIndex); it != d->textCache.constEnd())
    return it.value();
  const PdfPageEntry &page = d->pages.at(pageIndex);
  const QByteArray content = d->gatherContents(page.contents);
  QString out;
  d->executeStream(content, page.resources, nullptr, &out, 0);
  out = out.trimmed();
  d->textCache.insert(pageIndex, out);
  return out;
}

QImage PdfDoc::renderPage(int pageIndex, const QSize &targetPixelSize) const
{
  if (!d || !d->valid || pageIndex < 0 || pageIndex >= d->pages.size()) return {};
  const QSizeF pt = pagePointSize(pageIndex);
  const double pw = qMax(1.0, pt.width());
  const double ph = qMax(1.0, pt.height());
  const double sx = qMax(1, targetPixelSize.width()) / pw;
  const double sy = qMax(1, targetPixelSize.height()) / ph;
  const double scale = qMin(sx, sy);
  return renderPageScaled(pageIndex, scale * 72.0 / 96.0);
}

QImage PdfDoc::renderPageScaled(int pageIndex, double scale) const
{
  if (!d || !d->valid || pageIndex < 0 || pageIndex >= d->pages.size()) return {};
  const PdfPageEntry &page = d->pages.at(pageIndex);
  const QRectF vb = page.viewBox();
  const QSizeF pt = page.pointSize();
  const double pxPerPt = qBound(0.05, scale * (96.0 / 72.0), 8.0);
  int imgW = qBound(1, qRound(pt.width() * pxPerPt), kMaxRenderDim);
  int imgH = qBound(1, qRound(pt.height() * pxPerPt), kMaxRenderDim);
  if (qint64(imgW) * qint64(imgH) > kMaxImagePixels) {
    const double factor = std::sqrt(double(kMaxImagePixels) / double(qint64(imgW) * imgH));
    imgW = qMax(1, int(imgW * factor));
    imgH = qMax(1, int(imgH * factor));
  }

  QImage img(imgW, imgH, QImage::Format_RGB32);
  img.fill(Qt::white);

  QPainter painter(&img);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

  const int rot = ((page.rotate % 360) + 360) % 360;
  painter.scale(imgW / qMax(1.0, pt.width()), imgH / qMax(1.0, pt.height()));
  if (rot == 90) {
    painter.translate(vb.height(), 0);
    painter.rotate(90);
  } else if (rot == 180) {
    painter.translate(vb.width(), vb.height());
    painter.rotate(180);
  } else if (rot == 270) {
    painter.translate(0, vb.width());
    painter.rotate(270);
  }
  // Map PDF bottom-left origin to Qt top-left origin.
  painter.translate(0.0, vb.height());
  painter.scale(1.0, -1.0);
  // Note: mediaBox/cropBox are stored as QRectF(left, pdfBottom, width, height),
  // so the PDF bottom origin is vb.top() (vb.y()), NOT QRectF::bottom().
  painter.translate(-vb.left(), -vb.top());

  const QByteArray content = d->gatherContents(page.contents);
  d->executeStream(content, page.resources, &painter, nullptr, 0);
  painter.end();
  return img;
}

} // namespace lazycoder

#include "ziputil.h"

#include <zlib.h>

#include <QDataStream>
#include <QIODevice>

namespace lcweb {

quint32 zipCrc32(const QByteArray &data)
{
  uLong crc = ::crc32(0L, Z_NULL, 0);
  if (!data.isEmpty())
    crc = ::crc32(crc, reinterpret_cast<const Bytef *>(data.constData()),
                  uInt(data.size()));
  return quint32(crc);
}

namespace {

void put16(QByteArray &out, quint16 value)
{
  out.append(char(value & 0xff));
  out.append(char((value >> 8) & 0xff));
}

void put32(QByteArray &out, quint32 value)
{
  put16(out, quint16(value & 0xffff));
  put16(out, quint16((value >> 16) & 0xffff));
}

quint16 get16(const QByteArray &data, int offset)
{
  if (offset < 0 || offset + 2 > data.size()) return 0;
  const auto *p = reinterpret_cast<const uchar *>(data.constData() + offset);
  return quint16(p[0]) | (quint16(p[1]) << 8);
}

quint32 get32(const QByteArray &data, int offset)
{
  return quint32(get16(data, offset)) | (quint32(get16(data, offset + 2)) << 16);
}

} // namespace

QByteArray zipStore(const QHash<QString, QByteArray> &entries)
{
  QByteArray out;
  QByteArray central;
  const QStringList names = entries.keys();
  for (const QString &name : names) {
    const QByteArray data = entries.value(name);
    const QByteArray nameBytes = name.toUtf8();
    const quint32 crc = zipCrc32(data);
    const int offset = out.size();

    // Local file header.
    put32(out, 0x04034b50u);
    put16(out, 20);          // version needed
    put16(out, 0x0800);      // UTF-8 filename flag
    put16(out, 0);           // stored
    put16(out, 0);           // time
    put16(out, 0);           // date
    put32(out, crc);
    put32(out, quint32(data.size()));
    put32(out, quint32(data.size()));
    put16(out, quint16(nameBytes.size()));
    put16(out, 0);
    out.append(nameBytes);
    out.append(data);

    // Central directory record.
    put32(central, 0x02014b50u);
    put16(central, 20);
    put16(central, 20);
    put16(central, 0x0800);
    put16(central, 0);
    put16(central, 0);
    put16(central, 0);
    put32(central, crc);
    put32(central, quint32(data.size()));
    put32(central, quint32(data.size()));
    put16(central, quint16(nameBytes.size()));
    put16(central, 0);       // extra
    put16(central, 0);       // comment
    put16(central, 0);       // disk
    put16(central, 0);       // internal attrs
    put32(central, 0);       // external attrs
    put32(central, quint32(offset));
    central.append(nameBytes);
  }
  const int centralOffset = out.size();
  out.append(central);
  put32(out, 0x06054b50u);
  put16(out, 0);
  put16(out, 0);
  put16(out, quint16(names.size()));
  put16(out, quint16(names.size()));
  put32(out, quint32(central.size()));
  put32(out, quint32(centralOffset));
  put16(out, 0);
  return out;
}

bool zipRead(const QByteArray &archive, QHash<QString, QByteArray> *out)
{
  out->clear();
  // Find End Of Central Directory.
  int eocd = -1;
  for (int i = archive.size() - 22; i >= 0 && i >= archive.size() - 65557; --i) {
    if (get32(archive, i) == 0x06054b50u) { eocd = i; break; }
  }
  if (eocd < 0) return false;
  const int count = get16(archive, eocd + 10);
  int pos = int(get32(archive, eocd + 16));
  for (int n = 0; n < count; ++n) {
    if (get32(archive, pos) != 0x02014b50u) return false;
    const quint16 method = get16(archive, pos + 10);
    const quint32 compSize = get32(archive, pos + 20);
    const quint32 uncompSize = get32(archive, pos + 24);
    const quint16 nameLen = get16(archive, pos + 28);
    const quint16 extraLen = get16(archive, pos + 30);
    const quint16 commentLen = get16(archive, pos + 32);
    const quint32 localOffset = get32(archive, pos + 42);
    if (pos + 46 + nameLen > archive.size()) return false;
    const QString name = QString::fromUtf8(archive.mid(pos + 46, nameLen));
    // Local header -> data start.
    if (get32(archive, int(localOffset)) != 0x04034b50u) return false;
    const int dataStart = int(localOffset) + 30 + get16(archive, int(localOffset) + 26)
        + get16(archive, int(localOffset) + 28);
    if (dataStart + int(compSize) > archive.size()) return false;
    const QByteArray compressed = archive.mid(dataStart, int(compSize));
    QByteArray data;
    if (method == 0) {
      data = compressed;
    } else if (method == 8) {
      data.resize(int(uncompSize));
      z_stream stream{};
      stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(compressed.constData()));
      stream.avail_in = compressed.size();
      stream.next_out = reinterpret_cast<Bytef *>(data.data());
      stream.avail_out = data.size();
      if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
      const int rc = inflate(&stream, Z_FINISH);
      inflateEnd(&stream);
      if (rc != Z_STREAM_END && rc != Z_OK) return false;
      if (stream.total_out != uncompSize) data.truncate(int(stream.total_out));
    } else {
      return false; // unsupported compression method
    }
    (*out)[name] = data;
    pos += 46 + nameLen + extraLen + commentLen;
  }
  return true;
}

} // namespace lcweb

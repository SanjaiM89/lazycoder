// Minimal ZIP reader/writer for Office Open XML documents (DOCX/XLSX are
// ZIP archives). Writer uses stored (uncompressed) entries so no compression
// library is needed to create files; reader inflates deflated entries with
// zlib, which is what Excel/Word produce.
#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>

namespace lcweb {

// Returns a complete .zip archive containing `entries` (path -> bytes).
QByteArray zipStore(const QHash<QString, QByteArray> &entries);

// Reads central-directory entries: path -> uncompressed bytes. Returns false
// (and leaves `out` empty) when the archive is not a readable ZIP.
bool zipRead(const QByteArray &archive, QHash<QString, QByteArray> *out);

// CRC-32 of `data` (ZIP flavour), exposed for tests.
quint32 zipCrc32(const QByteArray &data);

} // namespace lcweb

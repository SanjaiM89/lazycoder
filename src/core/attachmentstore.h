// Content-addressed store for attachment bytes that are too large to keep
// inline as base64 data URLs. Attachments stay as small JSON records pointing
// at these files; only the model request path reads the bytes back, bounded.
#pragma once

#include <QByteArray>
#include <QString>

namespace lazycoder::attachments {

QString directory();
QString storeBytes(const QByteArray &bytes, const QString &fileNameHint,
                   const QString &mime = QString());
QByteArray loadBytes(const QString &path, qint64 maxBytes = 16LL * 1024 * 1024,
                     QString *error = nullptr);
bool isStorePath(const QString &path);

} // namespace lazycoder::attachments

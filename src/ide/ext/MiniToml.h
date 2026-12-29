#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QString>

// Small TOML subset parser used for Zed-style extension.toml and language
// config.toml manifests. Supports tables, array-of-tables, dotted keys,
// strings, numbers, booleans, arrays and inline tables.
QJsonObject parseMiniToml(const QByteArray &data, QString *error = nullptr);

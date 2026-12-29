#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

// Lightweight WebAssembly binary inspector for Zed-style binary extensions.
// Accepts core modules (version 1) and component-model binaries (version
// 0x0d) and reads custom sections (including embedded JSON metadata) plus
// core-module exports. No code is executed here; the host treats the binary
// as a declarative extension bundle and validates it before activation.
struct WasmInfo {
    bool valid = false;
    bool component = false;
    bool hasMetadata = false;
    qint64 size = 0;
    QString error;
    QStringList customSections;
    QStringList exports;
    QJsonObject metadata;
};

WasmInfo inspectWasmBinary(const QByteArray &bytes);
WasmInfo inspectWasmFile(const QString &path);

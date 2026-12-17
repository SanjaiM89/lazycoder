// Document creation, parsing (for editing uploaded files) and the HTTP
// handlers behind them.
//
// Create:  POST /api/documents  {kind,title,sections,table,sheets?}
//          kind = pdf | xlsx | docx | csv | md | txt | html
// Parse:   POST /api/documents/parse  {name, dataBase64}
//          -> {kind, title, text?, table?, sheets?} so the web UI can show an
//          uploaded spreadsheet/PDF/document in an editor and write it back.
//          PDF text extraction is best-effort (simple Tj/TJ streams); it is
//          exact for PDFs this backend produced.
#pragma once

#include "httpserver.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>

namespace lcweb {

bool renderDocument(const QJsonObject &document, QByteArray *bytes, QString *fileName,
                    QString *mimeType, QString *error);

// Best-effort extraction of editable content from an uploaded file.
QJsonObject parseDocument(const QByteArray &bytes, const QString &fileName);

void handleDocuments(const Request &request, Response &response);
void handleDocumentParse(const Request &request, Response &response);

} // namespace lcweb

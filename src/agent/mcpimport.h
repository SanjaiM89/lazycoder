// MCP configuration import: Claude Desktop `mcpServers` JSON and MCPB
// (`.mcpb`) bundles. Bundles are hostile archives: extraction is bounded by
// size/entry caps and rejects absolute or parent-traversal paths.
#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace lazycoder {

struct McpImportResult {
  bool ok = false;
  QString error;
  QStringList warnings;
  QJsonObject servers; // server name -> settings entry
  QString installDir;  // extracted bundle directory (mcpb only)
};

// Accepts a Claude Desktop config document ({"mcpServers": {...}}) or a raw
// name -> server map. Invalid entries are skipped with warnings; every valid
// entry keeps its original keys.
McpImportResult parseClaudeDesktopConfig(const QByteArray &json);
McpImportResult parseClaudeDesktopConfigFile(const QString &path);

// Extracts a .mcpb ZIP bundle to installRoot (default: userDataDir()/mcpb/<name>)
// and returns its server configuration with variables, user_config defaults
// and platform overrides applied.
McpImportResult importMcpbBundle(const QString &path, const QString &installRoot = QString());

// Merges imported servers into an existing map without replacing existing
// names; collisions are reported in `skipped`.
QJsonObject mergeImportedServers(const QJsonObject &existing, const QJsonObject &imported,
                                 QStringList *skipped = nullptr);

} // namespace lazycoder

// MCP tool bridge: ACP engines receive a stdio MCP server (this binary with
// --mcp-bridge) exposing the app's tools. Every call is forwarded over a
// loopback TCP socket to the running app, so file edits, shell commands and
// goal changes run through our own executor. Port of mcp-tools.js.
#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>

class QTcpServer;
class QTcpSocket;

namespace lazycoder {

class McpBridge : public QObject {
  Q_OBJECT
public:
  using ExecuteFn = std::function<void(const QString &sessionId, const QString &name,
                                       const QJsonObject &args,
                                       const std::function<void(const QString &text, bool ok)> &done)>;

  explicit McpBridge(ExecuteFn execute, QObject *parent = nullptr);
  ~McpBridge() override;

  bool listening() const { return port_ > 0; }
  int port() const { return port_; }
  QString tokenFor(const QString &sessionId);
  void revokeSession(const QString &sessionId);
  QJsonObject mcpServerFor(const QString &sessionId);

private:
  void onNewConnection();
  void onSocketData(QTcpSocket *socket);

  ExecuteFn execute_;
  QTcpServer *server_ = nullptr;
  int port_ = 0;
  QHash<QString, QString> sessionsByToken_;
  QHash<QTcpSocket *, QByteArray> buffers_;
};

// `--mcp-bridge` client mode: stdio MCP server forwarding to the bridge.
int runMcpBridgeClient();

} // namespace lazycoder

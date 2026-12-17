// Model routing + streaming chat proxy.
//
//   house models  -> the LazyCoder proxy endpoint (our two models)
//   endpoint      -> the user's own OpenAI-compatible endpoint + BYO key
//                    (headers per request; keys are never stored server-side)
//   opencode/agy  -> the local OpenCode / Antigravity CLIs, stdout streamed
//
// Every chat persists exactly one user message (the new one) and one
// assistant message to Storage. Skills, Neo4j memory facts and attached-file
// text are injected as system context. For HTTP routes with MCP servers
// configured, upstream `tool_calls` are executed against those servers and
// the loop continues (max 5 rounds) — the Claude Code-style tool model.
#pragma once

#include "httpserver.h"
#include "builtin.h"
#include "mcpclient.h"

#include <QJsonObject>
#include <QString>

class QNetworkAccessManager;

namespace lcweb {

class Storage;

struct RouteConfig {
  QString baseUrl = QStringLiteral("https://chat.lazyconverter.space/v1");
  QString apiKey;      // website token, or the user's own endpoint key
  QString engine = QStringLiteral("local"); // local | opencode | antigravity
  QString cliPath;     // opencode/agy executable override
  QString model;
};

class ChatProxy {
public:
  ChatProxy();
  QJsonObject modelCatalog() const;
  McpManager &mcp() { return mcp_; }
  BuiltinTools &builtins() { return builtins_; }

  // Streams the answer as SSE (OpenAI-style deltas plus `lazycoder_event`
  // activity events for tool calls). `userId` scopes skills/memory/MCP.
  void handleChat(const Request &request, Response &response, const RouteConfig &config,
                  Storage *storage, const QString &sessionId, const QString &userId);

private:
  QNetworkAccessManager *network_;
  McpManager mcp_;
  BuiltinTools builtins_;
};

} // namespace lcweb

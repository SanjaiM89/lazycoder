#include "chatproxy.h"
#include "dockersandbox.h"
#include "storage.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QProcess>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>
#include <memory>

namespace lcweb {

namespace {

const QJsonArray kHouseModels{
    QJsonObject{{QStringLiteral("id"), QStringLiteral("muse-ember-1.1-free")},
                {QStringLiteral("name"), QStringLiteral("Muse Ember 1.1")},
                {QStringLiteral("provider"), QStringLiteral("LazyCoder")},
                {QStringLiteral("unlimited"), true},
                {QStringLiteral("efforts"), QJsonArray{QStringLiteral("low"), QStringLiteral("high"), QStringLiteral("max")}}},
    QJsonObject{{QStringLiteral("id"), QStringLiteral("subq-savant-1.4-free")},
                {QStringLiteral("name"), QStringLiteral("SubQ Savant 1.4")},
                {QStringLiteral("provider"), QStringLiteral("LazyCoder")},
                {QStringLiteral("unlimited"), true},
                {QStringLiteral("efforts"), QJsonArray{QStringLiteral("low"), QStringLiteral("high"), QStringLiteral("max")}}},
};

QByteArray sseChunk(const QString &text)
{
  const QJsonObject event{{QStringLiteral("choices"),
                           QJsonArray{QJsonObject{
                               {QStringLiteral("delta"), QJsonObject{{QStringLiteral("content"), text}}}}}}};
  return "data: " + QJsonDocument(event).toJson(QJsonDocument::Compact) + "\n\n";
}

QByteArray sseEvent(const QJsonObject &event)
{
  return "data: " + QJsonDocument(event).toJson(QJsonDocument::Compact) + "\n\n";
}

// State for one streaming CLI engine process.
struct EngineStream {
  std::shared_ptr<Response> response;
  QByteArray tail;        // partial stdout line
  QByteArray stderrText;  // first 4 KB of stderr for error messages
  QString assistantText;
  QHash<QString, QString> textState;  // text part id -> full text emitted so far
  QHash<QString, QString> partTypes;  // part id -> "text" | "reasoning"
  bool done = false;
  bool sawError = false;
  QString errorMessage;
  QStringList tempFiles;  // image files written for the CLI, removed at end
};

void streamEngineText(const std::shared_ptr<EngineStream> &stream, const QString &text)
{
  if (text.isEmpty()) return;
  stream->assistantText += text;
  stream->response->write(sseChunk(text));
}

// OpenCode nests the provider error under event.error.data.
QString openCodeErrorMessage(const QJsonObject &event)
{
  const QJsonValue error = event.value(QStringLiteral("error"));
  if (error.isString() && !error.toString().trimmed().isEmpty())
    return error.toString().trimmed().left(500);
  const QJsonObject errorObject = error.toObject();
  const QJsonValue dataValue = errorObject.value(QStringLiteral("data"));
  const QJsonObject data = dataValue.toObject();
  QStringList candidates;
  if (dataValue.isString()) candidates << dataValue.toString();
  candidates << data.value(QStringLiteral("message")).toString()
             << data.value(QStringLiteral("responseBody")).toString()
             << errorObject.value(QStringLiteral("message")).toString()
             << event.value(QStringLiteral("message")).toString();
  for (const QString &candidate : candidates) {
    if (!candidate.trimmed().isEmpty()) return candidate.trimmed().left(500);
  }
  const QString name = errorObject.value(QStringLiteral("name")).toString(
      errorObject.value(QStringLiteral("type")).toString());
  if (!name.isEmpty()) {
    const int status = data.value(QStringLiteral("statusCode")).toInt(
        errorObject.value(QStringLiteral("statusCode")).toInt());
    return status > 0 ? QStringLiteral("%1 (HTTP %2)").arg(name).arg(status) : name;
  }
  return QStringLiteral("OpenCode reported an error without details");
}

// `retryAfterMs` says when the free tier reopens; a bare "limit reached"
// leaves the dashboard with no idea whether to wait a minute or an hour.
void appendRetryHint(QString &message, const QJsonObject &error)
{
  const int retryAfterMs = error.value(QStringLiteral("retryAfterMs")).toInt();
  if (retryAfterMs > 0)
    message += QStringLiteral(" Try again in about %1 min.").arg((retryAfterMs + 59999) / 60000);
}

// Handles one `opencode run --format json` event line. Mirrors the desktop
// parseOpenCode: text parts carry the full text so far (emit only the new
// suffix), message.part.delta carries incremental deltas, reasoning parts go
// to reasoning_content, and error events surface the provider message.
void parseOpenCodeEvent(const std::shared_ptr<EngineStream> &stream, const QJsonObject &event)
{
  const QString type = event.value(QStringLiteral("type")).toString();
  const QJsonObject props = event.value(QStringLiteral("properties")).toObject();
  QJsonObject part = event.value(QStringLiteral("part")).toObject();
  if (type == QStringLiteral("message.part.updated") && props.contains(QStringLiteral("part")))
    part = props.value(QStringLiteral("part")).toObject();
  if (part.value(QStringLiteral("ignored")).toBool() || part.value(QStringLiteral("synthetic")).toBool())
    return;

  if (type == QStringLiteral("message.part.delta") && props.value(QStringLiteral("delta")).isString()) {
    const QString field = props.value(QStringLiteral("field")).toString();
    if (field == QStringLiteral("text") || field.isEmpty()) {
      const QString id = props.value(QStringLiteral("partID")).toString(QStringLiteral("text"));
      const QString delta = props.value(QStringLiteral("delta")).toString();
      if (stream->partTypes.value(id) == QStringLiteral("reasoning")) {
        if (!delta.isEmpty()) {
          stream->response->write(sseEvent(QJsonObject{
              {QStringLiteral("choices"),
               QJsonArray{QJsonObject{{QStringLiteral("delta"),
                                       QJsonObject{{QStringLiteral("reasoning_content"), delta}}}}}}}));
        }
      } else {
        streamEngineText(stream, delta);
      }
    }
    return;
  }

  if (type == QStringLiteral("message.updated")
      && props.value(QStringLiteral("info")).toObject().contains(QStringLiteral("error"))) {
    stream->sawError = true;
    const QJsonObject error = props.value(QStringLiteral("info")).toObject()
                                  .value(QStringLiteral("error")).toObject();
    stream->errorMessage = openCodeErrorMessage(QJsonObject{
        {QStringLiteral("error"), error}});
    appendRetryHint(stream->errorMessage, error);
    return;
  }
  if (type == QStringLiteral("error") || type == QStringLiteral("session.error")) {
    stream->sawError = true;
    stream->errorMessage = openCodeErrorMessage(event);
    appendRetryHint(stream->errorMessage, event.value(QStringLiteral("error")).toObject());
    return;
  }

  const QString partType = part.value(QStringLiteral("type")).toString();
  // Tool calls from opencode (shell, write, read, edit, glob...). Emit each
  // update as a tool activity so the chat shows what the agent is doing.
  if (type == QStringLiteral("tool_use") || type == QStringLiteral("tool")
      || partType == QStringLiteral("tool")) {
    const QJsonObject state = part.value(QStringLiteral("state")).toObject();
    QString status = state.value(QStringLiteral("status")).toString(QStringLiteral("running"));
    if (status == QStringLiteral("pending") || status == QStringLiteral("in_progress")) status = QStringLiteral("running");
    else if (status == QStringLiteral("error")) status = QStringLiteral("failed");
    const QString tool = part.value(QStringLiteral("tool")).toString(
        part.value(QStringLiteral("name")).toString(QStringLiteral("tool")));
    const QJsonObject input = state.value(QStringLiteral("input")).toObject();
    QString summary;
    for (const char *key : {"command", "filePath", "path", "pattern", "url", "description"}) {
      const QString value = input.value(QLatin1String(key)).toString();
      if (!value.trimmed().isEmpty()) { summary = value.trimmed(); break; }
    }
    if (summary.isEmpty() && !input.isEmpty())
      summary = QString::fromUtf8(QJsonDocument(input).toJson(QJsonDocument::Compact));
    if (summary.size() > 500) summary = summary.left(500) + QStringLiteral("…");
    QString output = state.value(QStringLiteral("output")).toString();
    if (output.isEmpty()) output = state.value(QStringLiteral("error")).toString();
    if (output.isEmpty() && state.value(QStringLiteral("metadata")).toObject()
            .value(QStringLiteral("content")).isArray()) {
      QStringList parts;
      for (const QJsonValue &item : state.value(QStringLiteral("metadata")).toObject()
               .value(QStringLiteral("content")).toArray()) {
        const QString text = item.toObject().value(QStringLiteral("text")).toString();
        if (!text.isEmpty()) parts << text;
      }
      output = parts.join(QStringLiteral("\n"));
    }
    if (output.size() > 6000) output = output.left(6000) + QStringLiteral("\n…");
    const QString id = part.value(QStringLiteral("id")).toString(
        part.value(QStringLiteral("partID")).toString());
    stream->response->write(sseEvent(QJsonObject{
        {QStringLiteral("lazycoder_event"), QStringLiteral("tool")},
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), tool},
        {QStringLiteral("input"), summary},
        {QStringLiteral("output"), output},
        {QStringLiteral("status"), status}}));
    return;
  }
  if (type == QStringLiteral("text") || partType == QStringLiteral("text")
      || type == QStringLiteral("reasoning") || partType == QStringLiteral("reasoning")) {
    const bool reasoning = type == QStringLiteral("reasoning") || partType == QStringLiteral("reasoning");
    const QString rawId = part.value(QStringLiteral("id")).toString(QStringLiteral("text"));
    const QString key = reasoning ? QStringLiteral("reasoning:") + rawId : rawId;
    stream->partTypes.insert(rawId, reasoning ? QStringLiteral("reasoning") : QStringLiteral("text"));
    const QJsonValue textValue = part.value(QStringLiteral("text"));
    const QString deltaValue = part.value(QStringLiteral("delta")).toString(
        event.value(QStringLiteral("delta")).toString());
    QString delta;
    if (textValue.isString()) {
      const QString next = textValue.toString();
      const QString previous = stream->textState.value(key);
      if (next == previous) return;
      delta = (!previous.isEmpty() && next.startsWith(previous)) ? next.mid(previous.size()) : next;
      stream->textState.insert(key, next);
    } else if (!deltaValue.isEmpty()) {
      stream->textState.insert(key, stream->textState.value(key) + deltaValue);
      delta = deltaValue;
    }
    if (delta.isEmpty()) return;
    if (reasoning) {
      stream->response->write(sseEvent(QJsonObject{
          {QStringLiteral("choices"),
           QJsonArray{QJsonObject{{QStringLiteral("delta"),
                                   QJsonObject{{QStringLiteral("reasoning_content"), delta}}}}}}}));
    } else {
      streamEngineText(stream, delta);
    }
  }
}

// One engine stdout line -> stream. `opencode` events are parsed above;
// Antigravity stream-json pulls any "text"/"text_delta" field.
void handleEngineLine(const std::shared_ptr<EngineStream> &stream, bool opencode,
                      const QByteArray &line)
{
  const QByteArray trimmed = line.trimmed();
  if (trimmed.isEmpty()) return;
  if (!trimmed.startsWith('{')) return;
  const QJsonDocument document = QJsonDocument::fromJson(trimmed);
  if (!document.isObject()) return;
  const QJsonObject object = document.object();
  if (opencode) {
    parseOpenCodeEvent(stream, object);
    return;
  }
  QString text;
  if (object.contains(QStringLiteral("text"))) text = object.value(QStringLiteral("text")).toString();
  const QJsonObject part = object.value(QStringLiteral("part")).toObject();
  if (text.isEmpty() && part.contains(QStringLiteral("text")))
    text = part.value(QStringLiteral("text")).toString();
  const QJsonObject delta = object.value(QStringLiteral("delta")).toObject();
  if (text.isEmpty() && delta.contains(QStringLiteral("text")))
    text = delta.value(QStringLiteral("text")).toString();
  if (text.isEmpty() && object.value(QStringLiteral("event")).toString() == QStringLiteral("step_update")) {
    const QJsonObject step = object.value(QStringLiteral("step_update")).toObject();
    if (step.value(QStringLiteral("step_type")).toString() == QStringLiteral("agent_response"))
      text = step.value(QStringLiteral("text_delta")).toString();
  }
  streamEngineText(stream, text);
}

// The conversation as one prompt for a CLI engine (stateless backend: the
// whole history is passed, capped).
QString promptFromMessages(const QJsonArray &messages)
{
  QString prompt;
  for (const QJsonValue &value : messages) {
    const QJsonObject message = value.toObject();
    const QString role = message.value(QStringLiteral("role")).toString();
    const QString content = message.value(QStringLiteral("content")).toString();
    if (content.isEmpty()) continue;
    if (role == QLatin1String("user")) prompt += content + QLatin1String("\n\n");
    else prompt += QStringLiteral("[") + role + QStringLiteral("] ") + content + QLatin1String("\n\n");
  }
  if (prompt.size() > 300000) prompt = prompt.right(300000);
  return prompt.trimmed();
}

// ---- auto-compaction (model context window vs current context size) --------
int contextWindowFor(const QString &model)
{
  const QString m = model.toLower();
  if (m.contains(QLatin1String("gemini"))) return 1000000;
  if (m.contains(QLatin1String("claude")) || m.contains(QLatin1String("gpt-5"))
      || m.contains(QLatin1String("o3")) || m.contains(QLatin1String("o4"))) return 200000;
  if (m.contains(QLatin1String("gpt-4")) || m.contains(QLatin1String("muse-ember"))
      || m.contains(QLatin1String("subq-savant")) || m.contains(QLatin1String("deepseek"))
      || m.contains(QLatin1String("qwen")) || m.contains(QLatin1String("llama"))
      || m.contains(QLatin1String("nemotron")) || m.contains(QLatin1String("mimo"))
      || m.contains(QLatin1String("flint")) || m.contains(QLatin1String("hy4"))
      || m.contains(QLatin1String("big-pickle")) || m.contains(QLatin1String("tidepool"))) return 128000;
  return 128000;
}

int estimateTokens(const QString &text)
{
  return text.isEmpty() ? 0 : (text.size() + 3) / 4;
}

int messageTokens(const QJsonObject &message)
{
  return estimateTokens(message.value(QStringLiteral("content")).toString()) + 6;
}

struct CompactedHistory {
  QJsonArray messages;   // kept messages, oldest first
  QString summary;       // summary of dropped messages (injected into the system prompt)
  int tokens = 0;        // estimated tokens after compaction
  int window = 128000;   // model context window
  int dropped = 0;       // number of messages summarized
  bool compacted = false;
};

// Keeps the newest messages that fit in ~75% of the model context window and
// replaces older messages with a compact summary. Leaves room for the reply.
CompactedHistory compactHistory(const QJsonArray &history, const QString &system,
                                const QString &model)
{
  CompactedHistory out;
  out.window = contextWindowFor(model);
  const int budget = int(out.window * 0.75);
  const int systemTokens = estimateTokens(system);
  int total = systemTokens;
  for (const QJsonValue &value : history) total += messageTokens(value.toObject());
  if (total <= budget) {
    out.messages = history;
    out.tokens = total;
    return out;
  }
  const int summaryBudget = qMin(2500, qMax(300, budget / 10));
  const int keepBudget = qMax(256, budget - systemTokens - summaryBudget);
  int cut = history.size();
  int used = 0;
  QList<QJsonObject> kept;
  while (cut > 0) {
    const QJsonObject message = history.at(cut - 1).toObject();
    const int tokens = messageTokens(message);
    if (used + tokens > keepBudget) {
      if (kept.isEmpty()) {
        // Always keep the newest message, trimmed if needed.
        QJsonObject trimmed = message;
        const int maxChars = qMax(400, (keepBudget - used) * 4);
        trimmed[QStringLiteral("content")] = message.value(QStringLiteral("content")).toString().left(maxChars);
        kept.prepend(trimmed);
        used += messageTokens(trimmed);
        --cut;
      }
      break;
    }
    used += tokens;
    kept.prepend(message);
    --cut;
  }
  out.dropped = cut;
  out.compacted = cut > 0;
  QStringList lines;
  const int perMessage = cut > 0 ? qBound(80, (summaryBudget * 4) / (cut * 2), 600) : 0;
  for (int i = 0; i < cut; ++i) {
    const QJsonObject message = history.at(i).toObject();
    QString text = message.value(QStringLiteral("content")).toString().simplified();
    if (text.size() > perMessage) text = text.left(perMessage) + QStringLiteral("…");
    const QString role = message.value(QStringLiteral("role")).toString() == QLatin1String("user")
        ? QStringLiteral("User") : QStringLiteral("Assistant");
    lines << role + QStringLiteral(": ") + text;
  }
  out.summary = lines.join(QLatin1Char('\n'));
  if (out.summary.size() > summaryBudget * 4)
    out.summary = out.summary.right(summaryBudget * 4);
  QJsonArray messages;
  for (const QJsonObject &message : kept) messages.append(message);
  out.messages = messages;
  out.tokens = systemTokens + used + estimateTokens(out.summary);
  return out;
}

const char *kBaseSystem =
    "You are LazyCoder, a helpful AI assistant inside the LazyCoder web app. "
    "Answer clearly in Markdown. "
    "When the user asks you to create a real file (PDF, XLSX, DOCX, PPTX, CSV, image, HTML, Markdown, text, JSON), "
    "create the actual file in the user's workspace folder with code or tools. Never describe a PDF, "
    "spreadsheet or document as JSON or as an artifact JSON block. "
    "Use Python in the sandbox: `python3` on the OpenCode CLI, or the `lazy__sandbox_run` tool on API endpoints. "
    "Libraries available in the sandbox: reportlab (PDF), openpyxl (XLSX), python-docx (DOCX), "
    "python-pptx (PPTX), pillow and matplotlib (images), pandas. "
    "Save the file with a clear name and correct extension in the current folder (/workspace inside the sandbox). "
    "The app automatically shows new workspace files as real artifacts in the side panel for preview, download and share. "
    "In your reply, name the file and briefly summarize what it contains.";

// Tiny, predictable auto-memory: explicit remember-me requests and a few
// "fact about me" shapes. Deliberately conservative — no silent profiling.
QStringList heuristicFacts(const QString &userText)
{
  QStringList facts;
  const QString text = userText.trimmed();
  static const QRegularExpression rememberRe(
      QStringLiteral("(?i)remember(?: that|:)?\\s+(.+)"));
  const QRegularExpressionMatch remember = rememberRe.match(text);
  if (remember.hasMatch()) {
    facts << QStringLiteral("User asked to remember: ") + remember.captured(1).trimmed();
    return facts;
  }
  static const QRegularExpression nameRe(QStringLiteral("(?i)my name is\\s+([A-Za-z][A-Za-z .'-]{0,40})"));
  const QRegularExpressionMatch name = nameRe.match(text);
  if (name.hasMatch())
    facts << QStringLiteral("User's name is ") + name.captured(1).trimmed();
  static const QRegularExpression preferRe(QStringLiteral("(?i)i prefer\\s+(.{3,160})"));
  const QRegularExpressionMatch prefer = preferRe.match(text);
  if (prefer.hasMatch())
    facts << QStringLiteral("User prefers ") + prefer.captured(1).trimmed();
  static const QRegularExpression workRe(QStringLiteral("(?i)i (?:work as|am a|work on)\\s+(.{3,120})"));
  const QRegularExpressionMatch work = workRe.match(text);
  if (work.hasMatch())
    facts << QStringLiteral("User: I ") + (text.contains(QStringLiteral("work on"), Qt::CaseInsensitive)
                                                ? QStringLiteral("work on ")
                                                : QStringLiteral("work as/am a "))
          + work.captured(1).trimmed();
  return facts;
}

struct RoundState {
  std::shared_ptr<Response> response;
  Storage *storage = nullptr;
  QString sessionId;
  QString userId;
  QString model;
  QStringList historyRoles;
  QJsonArray messages;       // upstream messages (system first)
  QJsonArray tools;          // OpenAI tool definitions, may be empty
  QString baseUrl;
  QString apiKey;
  QString reasoningEffort;
  int round = 0;
  QString roundText;
  QString fullText;
  QByteArray tail;           // partial SSE line buffer
  QHash<int, QJsonObject> toolCalls; // index -> {id,name,arguments}
  std::function<void()> nextRound;   // self-reference for the tool loop
};

// ---- workspace file artifacts ------------------------------------------------
struct WorkspaceFileStamp {
  qint64 modified = 0;
  qint64 size = 0;
};

QHash<QString, WorkspaceFileStamp> snapshotWorkspace(const QString &dir)
{
  QHash<QString, WorkspaceFileStamp> out;
  if (dir.isEmpty()) return out;
  QDir root(dir);
  QDirIterator it(dir, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString path = it.next();
    const QString rel = root.relativeFilePath(path);
    if (rel.startsWith(QLatin1Char('.')) || rel.contains(QLatin1String("/."))) continue;
    const QFileInfo info(path);
    WorkspaceFileStamp stamp;
    stamp.modified = info.lastModified().toMSecsSinceEpoch();
    stamp.size = info.size();
    out.insert(rel, stamp);
  }
  return out;
}

QString artifactKindFor(const QString &fileName)
{
  const QString name = fileName.toLower();
  const int dot = name.lastIndexOf(QLatin1Char('.'));
  const QString ext = dot >= 0 ? name.mid(dot + 1) : QString();
  if (ext == QLatin1String("pdf")) return QStringLiteral("pdf");
  if (ext == QLatin1String("xlsx") || ext == QLatin1String("xls")) return QStringLiteral("xlsx");
  if (ext == QLatin1String("docx") || ext == QLatin1String("doc")) return QStringLiteral("docx");
  if (ext == QLatin1String("pptx") || ext == QLatin1String("ppt")) return QStringLiteral("pptx");
  if (ext == QLatin1String("csv") || ext == QLatin1String("tsv")) return QStringLiteral("csv");
  if (ext == QLatin1String("md") || ext == QLatin1String("markdown")) return QStringLiteral("md");
  if (ext == QLatin1String("txt")) return QStringLiteral("txt");
  if (ext == QLatin1String("html") || ext == QLatin1String("htm")) return QStringLiteral("html");
  if (ext == QLatin1String("json")) return QStringLiteral("json");
  if (ext == QLatin1String("png") || ext == QLatin1String("jpg") || ext == QLatin1String("jpeg")
      || ext == QLatin1String("webp") || ext == QLatin1String("gif") || ext == QLatin1String("svg"))
    return QStringLiteral("image");
  if (ext == QLatin1String("mp4") || ext == QLatin1String("webm") || ext == QLatin1String("mov")
      || ext == QLatin1String("m4v")) return QStringLiteral("video");
  if (ext == QLatin1String("mp3") || ext == QLatin1String("wav") || ext == QLatin1String("ogg")
      || ext == QLatin1String("m4a")) return QStringLiteral("audio");
  return QString();
}

QString artifactMimeFor(const QString &kind, const QString &fileName)
{
  const QString name = fileName.toLower();
  if (kind == QLatin1String("pdf")) return QStringLiteral("application/pdf");
  if (kind == QLatin1String("xlsx")) return QStringLiteral("application/vnd.openxmlformats-officedocument.spreadsheetml.sheet");
  if (kind == QLatin1String("docx")) return QStringLiteral("application/vnd.openxmlformats-officedocument.wordprocessingml.document");
  if (kind == QLatin1String("pptx")) return QStringLiteral("application/vnd.openxmlformats-officedocument.presentationml.presentation");
  if (kind == QLatin1String("csv")) return QStringLiteral("text/csv");
  if (kind == QLatin1String("md")) return QStringLiteral("text/markdown");
  if (kind == QLatin1String("txt")) return QStringLiteral("text/plain");
  if (kind == QLatin1String("html")) return QStringLiteral("text/html");
  if (kind == QLatin1String("json")) return QStringLiteral("application/json");
  if (kind == QLatin1String("image")) {
    if (name.endsWith(QLatin1String(".jpg")) || name.endsWith(QLatin1String(".jpeg"))) return QStringLiteral("image/jpeg");
    if (name.endsWith(QLatin1String(".webp"))) return QStringLiteral("image/webp");
    if (name.endsWith(QLatin1String(".gif"))) return QStringLiteral("image/gif");
    if (name.endsWith(QLatin1String(".svg"))) return QStringLiteral("image/svg+xml");
    return QStringLiteral("image/png");
  }
  if (kind == QLatin1String("video")) {
    if (name.endsWith(QLatin1String(".webm"))) return QStringLiteral("video/webm");
    if (name.endsWith(QLatin1String(".mov"))) return QStringLiteral("video/quicktime");
    return QStringLiteral("video/mp4");
  }
  if (kind == QLatin1String("audio")) {
    if (name.endsWith(QLatin1String(".wav"))) return QStringLiteral("audio/wav");
    if (name.endsWith(QLatin1String(".ogg"))) return QStringLiteral("audio/ogg");
    return QStringLiteral("audio/mpeg");
  }
  return QStringLiteral("application/octet-stream");
}

// New or changed workspace files from this turn become downloadable artifacts.
void emitWorkspaceArtifacts(const std::shared_ptr<Response> &response, Storage *storage,
                            const QString &userId, const QString &sessionId,
                            const QString &dir,
                            const QHash<QString, WorkspaceFileStamp> &before)
{
  if (!response || dir.isEmpty()) return;
  const QHash<QString, WorkspaceFileStamp> after = snapshotWorkspace(dir);
  QStringList changed;
  for (auto it = after.constBegin(); it != after.constEnd(); ++it) {
    if (before.contains(it.key())) {
      const WorkspaceFileStamp previous = before.value(it.key());
      if (previous.modified == it.value().modified && previous.size == it.value().size) continue;
    }
    changed << it.key();
  }
  changed.sort();
  for (const QString &rel : changed) {
    const QString name = QFileInfo(rel).fileName();
    const QString kind = artifactKindFor(name);
    if (kind.isEmpty()) continue;
    QFile file(dir + QLatin1Char('/') + rel);
    if (!file.open(QIODevice::ReadOnly)) continue;
    if (file.size() <= 0 || file.size() > 25 * 1024 * 1024) continue;
    const QByteArray bytes = file.readAll();
    file.close();
    if (!storage) continue;
    StoredFile stored;
    stored.userId = userId;
    stored.sessionId = sessionId;
    stored.name = name;
    stored.mime = artifactMimeFor(kind, name);
    stored.bytes = bytes;
    const QString fileId = storage->saveFile(stored);
    if (fileId.isEmpty()) continue;
    response->write(sseEvent(QJsonObject{
        {QStringLiteral("lazycoder_event"), QStringLiteral("artifact")},
        {QStringLiteral("id"), fileId},
        {QStringLiteral("name"), name},
        {QStringLiteral("mime"), stored.mime},
        {QStringLiteral("size"), bytes.size()},
        {QStringLiteral("kind"), kind}}));
  }
}

// ---- OpenCode CLI engine run ----------------------------------------------
// Free models are metered per model by the OpenCode free tier. When the
// selected one is metered out (or retired), the run retries the same prompt
// on the next free model instead of failing the whole turn: the "engine
// loop" the model picker advertises.
const QStringList kOpenCodeFreeModels = {
    QStringLiteral("opencode/big-pickle"),
    QStringLiteral("opencode/deepseek-v4.1-flash-free"),
    QStringLiteral("opencode/flint-v1.1-free"),
    QStringLiteral("opencode/hy4-flash-free"),
    QStringLiteral("opencode/iceman-free"),
    QStringLiteral("opencode/mimo-v2.6-flash-free"),
    QStringLiteral("opencode/muse-ember-1.1-free"),
    QStringLiteral("opencode/nemotron-3.5-lightning-free"),
    QStringLiteral("opencode/nemotron-3.5-super-vl-free"),
    QStringLiteral("opencode/subq-savant-1.4-free")};

bool isRetryableEngineError(const QString &message)
{
  return message.contains(QLatin1String("Free usage limit"), Qt::CaseInsensitive)
      || message.contains(QLatin1String("free-limit"), Qt::CaseInsensitive)
      || message.contains(QLatin1String("Model unavailable"), Qt::CaseInsensitive);
}

// One CLI engine turn: a streamed response plus the models still to try.
struct EngineRun {
  std::shared_ptr<EngineStream> stream;
  QString executable;
  QString prompt;
  QString sandboxDir;
  QStringList imageArgs;   // --file flags for attached images
  QStringList candidates;  // model ids, in attempt order
  int index = 0;
  bool opencode = true;
  QString sessionId;
  QString model;           // requested model, stored with the reply
  Storage *storage = nullptr;
  QString artifactDir;
  QHash<QString, WorkspaceFileStamp> workspaceBefore;
  QString userId;
};

void finishEngineRun(const std::shared_ptr<EngineRun> &run)
{
  const std::shared_ptr<EngineStream> &stream = run->stream;
  if (stream->done) return;
  stream->done = true;
  if (stream->assistantText.trimmed().isEmpty()) {
    if (!stream->errorMessage.isEmpty())
      streamEngineText(stream, stream->errorMessage);
    else if (!stream->stderrText.trimmed().isEmpty())
      streamEngineText(stream, QString::fromUtf8(stream->stderrText.trimmed().left(500)));
  }
  if (run->storage && !run->sessionId.isEmpty() && !stream->assistantText.isEmpty())
    run->storage->appendMessage(run->sessionId, QStringLiteral("assistant"), stream->assistantText,
                                run->model);
  emitWorkspaceArtifacts(stream->response, run->storage, run->userId, run->sessionId,
                         run->artifactDir, run->workspaceBefore);
  for (const QString &path : stream->tempFiles) QFile::remove(path);
  stream->tempFiles.clear();
  stream->response->write("data: [DONE]\n\n");
  stream->response->end();
}

void startEngineRun(const std::shared_ptr<EngineRun> &run);

// A process finished: rotate to the next free model on a retryable error,
// otherwise close the stream.
void continueEngineRun(const std::shared_ptr<EngineRun> &run, int exitCode,
                       QProcess::ExitStatus status, QProcess *process)
{
  const std::shared_ptr<EngineStream> &stream = run->stream;
  stream->tail += process->readAllStandardOutput();
  if (stream->stderrText.size() < 4000)
    stream->stderrText += process->readAllStandardError().left(4000 - stream->stderrText.size());
  if (!stream->tail.trimmed().isEmpty()) {
    handleEngineLine(stream, run->opencode, stream->tail);
    stream->tail.clear();
  }
  if (status == QProcess::CrashExit) {
    stream->sawError = true;
    stream->errorMessage = QStringLiteral("Engine crashed.");
  } else if (exitCode != 0 && !stream->sawError && stream->assistantText.isEmpty()) {
    stream->sawError = true;
    stream->errorMessage = QStringLiteral("Engine exited with code %1.").arg(exitCode);
  }
  const bool retryable = stream->assistantText.isEmpty() && isRetryableEngineError(stream->errorMessage);
  if (run->opencode && retryable && run->index + 1 < run->candidates.size()) {
    ++run->index;
    // Reset the per-attempt state but keep the response open.
    stream->tail.clear();
    stream->stderrText.clear();
    stream->errorMessage.clear();
    stream->sawError = false;
    stream->textState.clear();
    stream->partTypes.clear();
    startEngineRun(run);
    return;
  }
  finishEngineRun(run);
}

void startEngineRun(const std::shared_ptr<EngineRun> &run)
{
  const QString model = run->candidates.value(run->index);
  QStringList arguments;
  if (run->opencode) {
    // --standalone: run a private local server so the process keeps our
    // workspace cwd and PATH (the python→Docker sandbox wrappers).
    arguments << QStringLiteral("run") << QStringLiteral("--standalone")
              << QStringLiteral("--format") << QStringLiteral("json");
    if (!model.isEmpty()) arguments << QStringLiteral("--model") << model;
    arguments << run->imageArgs << run->prompt;
  } else {
    arguments << QStringLiteral("--print") << run->prompt << QStringLiteral("--output-format")
              << QStringLiteral("stream-json");
    if (!model.isEmpty()) arguments << QStringLiteral("--model") << model;
  }
  auto *process = new QProcess;
  // The prompt travels in argv, so stdin must be /dev/null: opencode drains
  // a piped stdin to EOF before it emits its first event, so an open pipe
  // hangs the turn forever with no output at all.
  process->setStandardInputFile(QProcess::nullDevice());
  if (run->opencode) {
    // Each user gets their own workspace folder. The python/python3
    // wrappers on PATH route code into the temporary Docker sandbox.
    process->setWorkingDirectory(run->sandboxDir);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString shim = DockerSandbox::shimPath(run->sandboxDir);
    const QString existingPath = env.value(QStringLiteral("PATH"));
    env.insert(QStringLiteral("PATH"),
               existingPath.isEmpty() ? shim : shim + QLatin1Char(':') + existingPath);
    // QProcess changes the real cwd but not the inherited PWD variable.
    env.insert(QStringLiteral("PWD"), run->sandboxDir);
    process->setProcessEnvironment(env);
  }
  QObject::connect(process, &QProcess::readyReadStandardOutput, process,
                   [process, run] {
    const std::shared_ptr<EngineStream> &stream = run->stream;
    stream->tail += process->readAllStandardOutput();
    int newline = -1;
    while ((newline = stream->tail.indexOf('\n')) >= 0) {
      const QByteArray line = stream->tail.left(newline);
      stream->tail.remove(0, newline + 1);
      handleEngineLine(stream, run->opencode, line);
    }
  });
  QObject::connect(process, &QProcess::readyReadStandardError, process,
                   [process, run] {
    const std::shared_ptr<EngineStream> &stream = run->stream;
    if (stream->stderrText.size() < 4000)
      stream->stderrText += process->readAllStandardError().left(4000 - stream->stderrText.size());
  });
  QObject::connect(process, &QProcess::finished, process,
                   [process, run](int exitCode, QProcess::ExitStatus status) {
    continueEngineRun(run, exitCode, status, process);
    process->deleteLater();
  });
  QObject::connect(process, &QProcess::errorOccurred, process,
                   [process, run](QProcess::ProcessError error) {
    if (error != QProcess::FailedToStart) return;
    run->stream->sawError = true;
    run->stream->errorMessage =
        QStringLiteral("Could not start the engine CLI (%1).").arg(process->errorString());
    finishEngineRun(run);
    process->deleteLater();
  });
  process->start(run->executable, arguments);
}

} // namespace

ChatProxy::ChatProxy() : network_(new QNetworkAccessManager)
{
}

QJsonObject ChatProxy::modelCatalog() const
{
  return QJsonObject{{QStringLiteral("house"), kHouseModels},
                     {QStringLiteral("engines"), QJsonArray{QStringLiteral("local"),
                                                            QStringLiteral("opencode"),
                                                            QStringLiteral("antigravity")}},
                     {QStringLiteral("document_kinds"),
                      QJsonArray{QStringLiteral("pdf"), QStringLiteral("xlsx"), QStringLiteral("docx"),
                                 QStringLiteral("csv"), QStringLiteral("md"), QStringLiteral("txt"),
                                 QStringLiteral("html")}}};
}

void ChatProxy::handleChat(const Request &request, Response &response, const RouteConfig &config,
                           Storage *storage, const QString &sessionId, const QString &userId)
{
  const QJsonObject body = QJsonDocument::fromJson(request.body).object();
  const QJsonArray history = body.value(QStringLiteral("messages")).toArray();
  QString model = config.model.isEmpty() ? body.value(QStringLiteral("model")).toString()
                                         : config.model;
  // Free OpenCode models are the house default: when the OpenCode engine is
  // chosen without a model, run the free Muse Ember instead of whatever the
  // CLI's own config happens to point at.
  if (config.engine == QLatin1String("opencode") && model.isEmpty())
    model = QStringLiteral("opencode/muse-ember-1.1-free");
  const QString effort = body.value(QStringLiteral("reasoning_effort")).toString(
      body.value(QStringLiteral("effort")).toString());
  const bool memoryEnabled = body.value(QStringLiteral("memory")).toBool(true);

  // ---- system context: base + skills + memory + files + project ----------
  QString system = QString::fromLatin1(kBaseSystem);
  system += QStringLiteral(
      "\n\n## Sandbox\n"
      "Python code runs inside an isolated Docker sandbox container (one container per task, no network, "
      "removed after the run; each user has their own workspace). "
      "On the OpenCode CLI, python3 and python are already routed into the sandbox with the current "
      "folder mounted at /workspace. With OpenAI-compatible endpoints, use the lazy__sandbox_run tool. "
      "Installed libraries: reportlab, openpyxl, python-docx, python-pptx, pillow, matplotlib, pandas. "
      "Save generated files (PDF, XLSX, DOCX, images) in the current workspace folder; the app "
      "automatically shows new workspace files in the side panel. Do not emit an `artifact` JSON "
      "block for files you created with code.");
  QStringList skillNamesSeen;
  const auto appendSkill = [&](const QString &name, const QString &description, const QString &skillBody) {
    if (name.isEmpty() || skillNamesSeen.contains(name)) return;
    skillNamesSeen << name;
    system += QStringLiteral("\n\n## Skill: %1\n").arg(name);
    if (!description.isEmpty()) system += description + QLatin1Char('\n');
    system += skillBody.left(6000);
  };
  QSet<QString> wantedSkills;
  for (const QJsonValue &value : body.value(QStringLiteral("skillNames")).toArray())
    wantedSkills.insert(value.toString());
  if (storage) {
    for (const StoredSkill &skill : storage->skills(userId)) {
      if (!wantedSkills.isEmpty() && !wantedSkills.contains(skill.name)) continue;
      appendSkill(skill.name, skill.description, skill.body);
    }
  }
  for (const QJsonValue &value : body.value(QStringLiteral("skills")).toArray()) {
    const QJsonObject skill = value.toObject();
    appendSkill(skill.value(QStringLiteral("name")).toString(),
                skill.value(QStringLiteral("description")).toString(),
                skill.value(QStringLiteral("body")).toString());
  }
  if (storage && memoryEnabled) {
    const QJsonArray facts = storage->memoryFacts(userId);
    if (!facts.isEmpty()) {
      system += QStringLiteral("\n\n## Things you remember about this user\n");
      for (const QJsonValue &fact : facts)
        system += QStringLiteral("- ") + fact.toString() + QLatin1Char('\n');
    }
  }
  int fileBudget = 24000;
  for (const QJsonValue &value : body.value(QStringLiteral("files")).toArray()) {
    const QJsonObject file = value.toObject();
    const QString text = file.value(QStringLiteral("text")).toString();
    if (text.isEmpty() || fileBudget <= 0) continue;
    system += QStringLiteral("\n\n## Attached file: %1\n%2")
                  .arg(file.value(QStringLiteral("name")).toString(), text.left(fileBudget));
    fileBudget -= text.size();
  }
  const QString projectInstruction = body.value(QStringLiteral("projectInstruction")).toString();
  if (!projectInstruction.isEmpty())
    system += QStringLiteral("\n\n## Project instructions\n") + projectInstruction;

  QJsonArray historyMessages;
  for (const QJsonValue &value : history) {
    const QJsonObject message = value.toObject();
    const QString role = message.value(QStringLiteral("role")).toString();
    if (role != QLatin1String("user") && role != QLatin1String("assistant")) continue;
    historyMessages.append(QJsonObject{{QStringLiteral("role"), role},
                                       {QStringLiteral("content"), message.value(QStringLiteral("content")).toString()}});
  }
  const CompactedHistory compacted = compactHistory(historyMessages, system, model);
  if (!compacted.summary.isEmpty()) {
    system += QStringLiteral("\n\n## Earlier conversation (auto-compacted to fit the model context window)\n")
              + compacted.summary;
  }
  QJsonArray upstreamMessages;
  upstreamMessages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("system")},
                                      {QStringLiteral("content"), system}});
  for (const QJsonValue &value : compacted.messages)
    upstreamMessages.append(value.toObject());
  const QJsonObject contextEvent{
      {QStringLiteral("lazycoder_event"), QStringLiteral("context")},
      {QStringLiteral("tokens"), compacted.tokens},
      {QStringLiteral("window"), compacted.window},
      {QStringLiteral("compacted"), compacted.compacted},
      {QStringLiteral("dropped"), compacted.dropped}};

  // ---- image attachments (pasted screenshots / uploaded images) ------------
  struct AttachedImage {
    QString name;
    QString mime;
    QByteArray bytes;
  };
  QVector<AttachedImage> images;
  for (const QJsonValue &value : body.value(QStringLiteral("files")).toArray()) {
    const QJsonObject file = value.toObject();
    const QString mime = file.value(QStringLiteral("mime")).toString();
    const QString kind = file.value(QStringLiteral("kind")).toString();
    if (kind != QLatin1String("image") && !mime.startsWith(QLatin1String("image/"))) continue;
    if (!storage) continue;
    const QString id = file.value(QStringLiteral("id")).toString();
    if (id.isEmpty()) continue;
    StoredFile stored;
    if (!storage->fileBytes(id, userId, &stored) || stored.bytes.isEmpty()) continue;
    if (stored.bytes.size() > 8 * 1024 * 1024) continue;
    QString mimeType = stored.mime.isEmpty() ? mime : stored.mime;
    if (mimeType.isEmpty()) mimeType = QStringLiteral("image/png");
    images.append({stored.name, mimeType, stored.bytes});
  }
  QStringList tempFiles;  // image files written for the CLI, removed at end

  // ---- persistence: exactly the new user message, exactly once ------------
  QString lastUserText;
  QString firstUserText;
  for (const QJsonValue &value : history) {
    const QJsonObject message = value.toObject();
    if (message.value(QStringLiteral("role")).toString() == QLatin1String("user")) {
      if (firstUserText.isEmpty()) firstUserText = message.value(QStringLiteral("content")).toString();
      lastUserText = message.value(QStringLiteral("content")).toString();
    }
  }
  if (storage && !sessionId.isEmpty() && !lastUserText.isEmpty()) {
    const QString projectId = body.value(QStringLiteral("projectId")).toString();
    if (storage->session(sessionId, userId).isEmpty())
      storage->ensureSession(sessionId, userId, projectId, firstUserText, model);
    storage->appendMessage(sessionId, QStringLiteral("user"), lastUserText, model);
    if (memoryEnabled && body.value(QStringLiteral("memoryGenerate")).toBool(true)) {
      for (const QString &fact : heuristicFacts(lastUserText))
        storage->rememberFact(userId, fact);
    }
  }

  // Snapshot the user's workspace before the turn so new files become artifacts.
  const QString artifactDir = DockerSandbox::workspaceForUser(userId);
  const QHash<QString, WorkspaceFileStamp> workspaceBefore = snapshotWorkspace(artifactDir);

  // ---- external CLI engines --------------------------------------------------
  if (config.engine == QLatin1String("opencode") || config.engine == QLatin1String("antigravity")) {
    const bool opencode = config.engine == QLatin1String("opencode");
    // Same binary discovery as the desktop app: an explicit CLI path wins,
    // then OPENCODE_BIN, then the standard install location, then PATH.
    QString executable = config.cliPath;
    if (executable.isEmpty() && opencode) {
      executable = qEnvironmentVariable("OPENCODE_BIN");
      if (executable.isEmpty()) {
        const QString installed = QDir::homePath() + QStringLiteral("/.opencode/bin/opencode");
        if (QFileInfo::exists(installed)) executable = installed;
      }
    }
    if (executable.isEmpty()) executable = opencode ? QStringLiteral("opencode") : QStringLiteral("agy");
    auto run = std::make_shared<EngineRun>();
    run->executable = executable;
    run->prompt = promptFromMessages(upstreamMessages);
    run->sandboxDir = artifactDir;
    run->opencode = opencode;
    run->sessionId = sessionId;
    run->model = model;
    run->storage = storage;
    run->artifactDir = artifactDir;
    run->workspaceBefore = workspaceBefore;
    run->userId = userId;
    run->candidates << model;
    if (opencode && kOpenCodeFreeModels.contains(model)) {
      // The free tier meters each model separately: fall through the rest of
      // the free list when the selected one is out of quota or retired.
      for (const QString &free : kOpenCodeFreeModels)
        if (!run->candidates.contains(free)) run->candidates << free;
    }
    if (opencode) {
      for (const AttachedImage &image : images) {
        QString suffix = QStringLiteral("png");
        if (image.mime.contains(QLatin1String("jpeg")) || image.mime.contains(QLatin1String("jpg"))) suffix = QStringLiteral("jpg");
        else if (image.mime.contains(QLatin1String("webp"))) suffix = QStringLiteral("webp");
        else if (image.mime.contains(QLatin1String("gif"))) suffix = QStringLiteral("gif");
        const QString path = QDir::tempPath() + QStringLiteral("/lazycoder-web-%1.%2")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces).left(8), suffix);
        QFile out(path);
        if (out.open(QIODevice::WriteOnly) && out.write(image.bytes) == image.bytes.size()) {
          out.close();
          run->imageArgs << QStringLiteral("--file") << path;
          tempFiles.append(path);
        }
      }
    }
    run->stream = std::make_shared<EngineStream>();
    run->stream->tempFiles = tempFiles;
    run->stream->response = std::make_shared<Response>(response);
    run->stream->response->begin(200, "text/event-stream",
                                 {{QStringLiteral("Cache-Control"),
                                   QStringLiteral("no-store, no-transform")}});
    run->stream->response->write(sseEvent(contextEvent));
    startEngineRun(run);
    return;
  }

  // ---- HTTP endpoint / house route ---------------------------------------------
  // Vision models get the attached images on the last user message as
  // OpenAI-style content parts ({type:"text"} + {type:"image_url"}).
  if (!images.isEmpty() && !config.baseUrl.isEmpty()) {
    for (int i = upstreamMessages.size() - 1; i >= 0; --i) {
      QJsonObject message = upstreamMessages.at(i).toObject();
      if (message.value(QStringLiteral("role")).toString() != QLatin1String("user")) continue;
      QJsonArray parts;
      const QString text = message.value(QStringLiteral("content")).toString();
      if (!text.isEmpty()) parts.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                    {QStringLiteral("text"), text}});
      for (const AttachedImage &image : images) {
        parts.append(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("image_url")},
            {QStringLiteral("image_url"),
             QJsonObject{{QStringLiteral("url"),
                          QStringLiteral("data:%1;base64,%2")
                              .arg(image.mime, QString::fromLatin1(image.bytes.toBase64()))}}}});
      }
      message[QStringLiteral("content")] = parts;
      upstreamMessages.replace(i, message);
      break;
    }
  }
  if (config.baseUrl.isEmpty()) {
    response.begin(400, "application/json");
    response.write(R"({"error":"no endpoint configured"})");
    response.end();
    return;
  }
  QString base = config.baseUrl;
  while (base.endsWith(QLatin1Char('/'))) base.chop(1);

  auto state = std::make_shared<RoundState>();
  state->response = std::make_shared<Response>(response);
  state->storage = storage;
  state->sessionId = sessionId;
  state->userId = userId;
  state->model = model;
  state->messages = upstreamMessages;
  state->baseUrl = base;
  state->apiKey = config.apiKey;
  state->reasoningEffort = (effort.isEmpty() || effort == QLatin1String("auto")) ? QString() : effort;

  const bool useMcp = body.value(QStringLiteral("mcp")).toBool(true);
  if (useMcp && storage) {
    builtins_.setStorage(storage);
    mcp_.setServers(storage->mcpServerList(userId));
    state->tools = mcp_.openAiTools();
    // Built-in connector tools (Settings -> Connectors toggles). Absent
    // `builtins` field = all groups enabled (back-compatible default).
    QStringList enabledGroups = BuiltinTools::groupNames();
    if (body.contains(QStringLiteral("builtins"))) {
      enabledGroups.clear();
      for (const QJsonValue &value : body.value(QStringLiteral("builtins")).toArray())
        enabledGroups << value.toString();
    }
    for (const QJsonValue &tool : builtins_.toolDefinitions(enabledGroups))
      state->tools.append(tool);
  }

  state->response->begin(200, "text/event-stream",
                         {{QStringLiteral("Cache-Control"),
                           QStringLiteral("no-store, no-transform")}});
  state->response->write(sseEvent(contextEvent));

  std::function<void()> doRound;
  doRound = [this, state, artifactDir, workspaceBefore]() mutable {
    QJsonObject payload;
    payload[QStringLiteral("model")] = state->model;
    payload[QStringLiteral("messages")] = state->messages;
    payload[QStringLiteral("stream")] = true;
    if (!state->reasoningEffort.isEmpty())
      payload[QStringLiteral("reasoning_effort")] = state->reasoningEffort;
    if (!state->tools.isEmpty())
      payload[QStringLiteral("tools")] = state->tools;

    QNetworkRequest upstream{QUrl(state->baseUrl + QStringLiteral("/chat/completions"))};
    upstream.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    if (!state->apiKey.isEmpty())
      upstream.setRawHeader("Authorization", "Bearer " + state->apiKey.toUtf8());
    QNetworkReply *reply = network_->post(
        upstream, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    state->roundText.clear();
    state->tail.clear();
    state->toolCalls.clear();

    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply, state]() {
      const QByteArray bytes = reply->readAll();
      QByteArray forwarded = bytes;
      forwarded.replace(QByteArrayLiteral("data: [DONE]\n\n"), QByteArray());
      forwarded.replace(QByteArrayLiteral("data: [DONE]\r\n\r\n"), QByteArray());
      state->response->write(forwarded);
      state->tail.append(bytes);
      int newline = -1;
      while ((newline = state->tail.indexOf('\n')) >= 0) {
        const QByteArray line = state->tail.left(newline).trimmed();
        state->tail.remove(0, newline + 1);
        if (!line.startsWith("data:")) continue;
        const QByteArray data = line.mid(5).trimmed();
        if (data.isEmpty() || data == "[DONE]") continue;
        const QJsonObject event = QJsonDocument::fromJson(data).object();
        const QJsonArray choices = event.value(QStringLiteral("choices")).toArray();
        if (choices.isEmpty()) continue;
        const QJsonObject delta = choices.first().toObject().value(QStringLiteral("delta")).toObject();
        const QString content = delta.value(QStringLiteral("content")).toString();
        if (!content.isEmpty()) state->roundText += content;
        for (const QJsonValue &callValue : delta.value(QStringLiteral("tool_calls")).toArray()) {
          const QJsonObject call = callValue.toObject();
          const int index = call.value(QStringLiteral("index")).toInt(0);
          QJsonObject acc = state->toolCalls.value(index);
          if (!call.value(QStringLiteral("id")).toString().isEmpty())
            acc[QStringLiteral("id")] = call.value(QStringLiteral("id")).toString();
          const QJsonObject fn = call.value(QStringLiteral("function")).toObject();
          if (!fn.value(QStringLiteral("name")).toString().isEmpty())
            acc[QStringLiteral("name")] = fn.value(QStringLiteral("name")).toString();
          if (!fn.value(QStringLiteral("arguments")).toString().isEmpty())
            acc[QStringLiteral("arguments")] = acc.value(QStringLiteral("arguments")).toString()
                + fn.value(QStringLiteral("arguments")).toString();
          state->toolCalls.insert(index, acc);
        }
      }
    });

    QObject::connect(reply, &QNetworkReply::errorOccurred, reply, [reply, state](QNetworkReply::NetworkError) {
      Q_UNUSED(reply);
      Q_UNUSED(state);
    });

    QObject::connect(reply, &QNetworkReply::finished, reply,
            [reply, state, this, artifactDir, workspaceBefore]() mutable {
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      const QByteArray rest = reply->readAll();
      reply->deleteLater();

      const auto finish = [&]() {
        if (state->storage && !state->sessionId.isEmpty() && !state->fullText.trimmed().isEmpty())
          state->storage->appendMessage(state->sessionId, QStringLiteral("assistant"),
                                        state->fullText, state->model);
        emitWorkspaceArtifacts(state->response, state->storage, state->userId, state->sessionId,
                               artifactDir, workspaceBefore);
        state->response->write("data: [DONE]\n\n");
        state->response->end();
      };

      if (status >= 400) {
        const QString detail = QString::fromUtf8(rest).left(400);
        state->response->write(sseChunk(
            QStringLiteral("\n\nUpstream error (%1): %2").arg(status).arg(detail)));
        finish();
        return;
      }
      if (!rest.isEmpty()) state->response->write(rest);
      state->fullText += state->roundText;

      // Tool-calling loop: run requested MCP tools, feed results back.
      const bool hasCalls = !state->toolCalls.isEmpty()
          && !state->toolCalls.begin()->value(QStringLiteral("name")).toString().isEmpty();
      if (hasCalls && !state->tools.isEmpty() && state->round < 5) {
        QJsonArray callsJson;
        QList<int> indexes = state->toolCalls.keys();
        std::sort(indexes.begin(), indexes.end());
        for (const int index : indexes) {
          const QJsonObject call = state->toolCalls.value(index);
          callsJson.append(QJsonObject{
              {QStringLiteral("id"), call.value(QStringLiteral("id")).toString()},
              {QStringLiteral("type"), QStringLiteral("function")},
              {QStringLiteral("function"),
               QJsonObject{{QStringLiteral("name"), call.value(QStringLiteral("name")).toString()},
                           {QStringLiteral("arguments"), call.value(QStringLiteral("arguments")).toString()}}}});
        }
        state->messages.append(QJsonObject{
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("content"), state->roundText},
            {QStringLiteral("tool_calls"), callsJson}});
        for (const QJsonValue &callValue : callsJson) {
          const QJsonObject call = callValue.toObject();
          const QString callId = call.value(QStringLiteral("id")).toString();
          const QString name = call.value(QStringLiteral("function")).toObject()
                                   .value(QStringLiteral("name")).toString();
          const QJsonObject args = QJsonDocument::fromJson(
              call.value(QStringLiteral("function")).toObject()
                  .value(QStringLiteral("arguments")).toString().toUtf8()).object();
          // Short human summary for the activity row (query, url, path, command…).
          QString inputSummary;
          for (const char *key : {"query", "url", "command", "path", "filePath", "file_path",
                                  "pattern", "description", "prompt", "title"}) {
            const QString candidate = args.value(QLatin1String(key)).toString().trimmed();
            if (!candidate.isEmpty()) { inputSummary = candidate; break; }
          }
          if (inputSummary.isEmpty() && !args.isEmpty())
            inputSummary = QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact));
          if (inputSummary.size() > 500) inputSummary = inputSummary.left(500) + QStringLiteral("…");
          state->response->write(sseEvent(QJsonObject{
              {QStringLiteral("lazycoder_event"), QStringLiteral("tool")},
              {QStringLiteral("id"), callId},
              {QStringLiteral("name"), name},
              {QStringLiteral("input"), inputSummary},
              {QStringLiteral("status"), QStringLiteral("running")}}));
          bool ok = false;
          const QString output = builtins_.handles(name)
              ? builtins_.call(name, args, state->userId, &ok)
              : mcp_.callTool(name, args, &ok);
          state->response->write(sseEvent(QJsonObject{
              {QStringLiteral("lazycoder_event"), QStringLiteral("tool")},
              {QStringLiteral("id"), callId},
              {QStringLiteral("name"), name},
              {QStringLiteral("input"), inputSummary},
              {QStringLiteral("status"), ok ? QStringLiteral("completed") : QStringLiteral("failed")},
              {QStringLiteral("output"), output.left(8000)}}));
          state->messages.append(QJsonObject{
              {QStringLiteral("role"), QStringLiteral("tool")},
              {QStringLiteral("tool_call_id"), call.value(QStringLiteral("id")).toString()},
              {QStringLiteral("content"), output.left(12000)}});
        }
        state->round += 1;
        state->nextRound();
        return;
      }
      finish();
    });
  };
  state->nextRound = doRound;
  doRound();
}

} // namespace lcweb

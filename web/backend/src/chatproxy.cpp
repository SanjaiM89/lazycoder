#include "chatproxy.h"
#include "storage.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QDir>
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
    stream->errorMessage = openCodeErrorMessage(QJsonObject{
        {QStringLiteral("error"),
         props.value(QStringLiteral("info")).toObject().value(QStringLiteral("error"))}});
    return;
  }
  if (type == QStringLiteral("error") || type == QStringLiteral("session.error")) {
    stream->sawError = true;
    stream->errorMessage = openCodeErrorMessage(event);
    return;
  }

  const QString partType = part.value(QStringLiteral("type")).toString();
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
  if (prompt.size() > 60000) prompt = prompt.right(60000);
  return prompt.trimmed();
}

const char *kBaseSystem =
    "You are LazyCoder, a helpful AI assistant inside the LazyCoder web app. "
    "Answer clearly in Markdown. "
    "When the user asks you to create a file, document, spreadsheet, "
    "presentation, PDF or self-contained page, include exactly one fenced "
    "block tagged `artifact` containing JSON the UI turns into a real "
    "downloadable file. Example:\n"
    "```artifact\n"
    "{\"kind\":\"xlsx\",\"title\":\"Budget\",\"sheets\":[{\"name\":\"Sheet1\","
    "\"headers\":[\"Item\",\"Cost\"],\"rows\":[[\"Rent\",\"1200\"]]}]}\n"
    "```\n"
    "kind is one of: pdf, xlsx, docx, csv, md, txt, html. For documents use "
    "\"sections\":[{\"heading\":\"...\",\"body\":\"...\"}] plus an optional "
    "\"table\":{\"headers\":[...],\"rows\":[[...]]}. For spreadsheets use "
    "\"sheets\":[{\"name\":\"...\",\"headers\":[...],\"rows\":[[...]]}]. "
    "Keep the JSON valid (no trailing commas, escape quotes). "
    "When editing values in an attached spreadsheet or document, emit a fresh "
    "artifact with the full updated contents so the user can download it.";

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

  QJsonArray upstreamMessages;
  upstreamMessages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("system")},
                                      {QStringLiteral("content"), system}});
  for (const QJsonValue &value : history) {
    const QJsonObject message = value.toObject();
    const QString role = message.value(QStringLiteral("role")).toString();
    if (role != QLatin1String("user") && role != QLatin1String("assistant")) continue;
    upstreamMessages.append(QJsonObject{{QStringLiteral("role"), role},
                                        {QStringLiteral("content"), message.value(QStringLiteral("content")).toString()}});
  }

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
    const QString prompt = promptFromMessages(upstreamMessages);
    QStringList arguments;
    if (opencode) {
      arguments << QStringLiteral("run") << QStringLiteral("--format") << QStringLiteral("json");
      if (!model.isEmpty()) arguments << QStringLiteral("--model") << model;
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
          arguments << QStringLiteral("--file") << path;
          tempFiles.append(path);
        }
      }
      arguments << prompt;
    } else {
      arguments << QStringLiteral("--print") << prompt << QStringLiteral("--output-format")
                << QStringLiteral("stream-json");
      if (!model.isEmpty()) arguments << QStringLiteral("--model") << model;
    }
    auto stream = std::make_shared<EngineStream>();
    stream->tempFiles = tempFiles;
    stream->response = std::make_shared<Response>(response);
    auto *process = new QProcess;
    // The prompt travels in argv, so stdin must be /dev/null: opencode drains
    // a piped stdin to EOF before it emits its first event, so an open pipe
    // hangs the turn forever with no output at all.
    process->setStandardInputFile(QProcess::nullDevice());
    const QString sid = sessionId;
    const QString mdl = model;
    Storage *store = storage;
    stream->response->begin(200, "text/event-stream",
                            {{QStringLiteral("Cache-Control"), QStringLiteral("no-store")}});
    QObject::connect(process, &QProcess::readyReadStandardOutput, process,
                     [process, stream, opencode] {
      stream->tail += process->readAllStandardOutput();
      int newline = -1;
      while ((newline = stream->tail.indexOf('\n')) >= 0) {
        const QByteArray line = stream->tail.left(newline);
        stream->tail.remove(0, newline + 1);
        handleEngineLine(stream, opencode, line);
      }
    });
    QObject::connect(process, &QProcess::readyReadStandardError, process,
                     [process, stream] {
      if (stream->stderrText.size() < 4000)
        stream->stderrText += process->readAllStandardError().left(4000 - stream->stderrText.size());
    });
    const auto finishStream = [stream, sid, store, mdl]() {
      if (stream->done) return;
      stream->done = true;
      if (stream->assistantText.trimmed().isEmpty()) {
        if (!stream->errorMessage.isEmpty())
          streamEngineText(stream, stream->errorMessage);
        else if (!stream->stderrText.trimmed().isEmpty())
          streamEngineText(stream, QString::fromUtf8(stream->stderrText.trimmed().left(500)));
      }
      if (store && !sid.isEmpty() && !stream->assistantText.isEmpty())
        store->appendMessage(sid, QStringLiteral("assistant"), stream->assistantText, mdl);
      for (const QString &path : stream->tempFiles) QFile::remove(path);
      stream->tempFiles.clear();
      stream->response->write("data: [DONE]\n\n");
      stream->response->end();
    };
    QObject::connect(process, &QProcess::finished, process,
                     [process, stream, opencode, finishStream](int exitCode, QProcess::ExitStatus status) {
      stream->tail += process->readAllStandardOutput();
      if (stream->stderrText.size() < 4000)
        stream->stderrText += process->readAllStandardError().left(4000 - stream->stderrText.size());
      if (!stream->tail.trimmed().isEmpty()) {
        handleEngineLine(stream, opencode, stream->tail);
        stream->tail.clear();
      }
      if (status == QProcess::CrashExit) {
        stream->sawError = true;
        stream->errorMessage = QStringLiteral("Engine crashed.");
      } else if (exitCode != 0 && !stream->sawError && stream->assistantText.isEmpty()) {
        stream->sawError = true;
        stream->errorMessage = QStringLiteral("Engine exited with code %1.").arg(exitCode);
      }
      finishStream();
      process->deleteLater();
    });
    QObject::connect(process, &QProcess::errorOccurred, process,
                     [process, stream, finishStream](QProcess::ProcessError error) {
      if (error != QProcess::FailedToStart) return;
      stream->sawError = true;
      stream->errorMessage = QStringLiteral("Could not start the engine CLI (%1).")
                                 .arg(process->errorString());
      finishStream();
      process->deleteLater();
    });
    process->start(executable, arguments);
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

  state->response->begin(200, "text/event-stream", {{QStringLiteral("Cache-Control"), QStringLiteral("no-store")}});

  std::function<void()> doRound;
  doRound = [this, state]() mutable {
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
            [reply, state, this]() mutable {
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      const QByteArray rest = reply->readAll();
      reply->deleteLater();

      const auto finish = [&]() {
        if (state->storage && !state->sessionId.isEmpty() && !state->fullText.trimmed().isEmpty())
          state->storage->appendMessage(state->sessionId, QStringLiteral("assistant"),
                                        state->fullText, state->model);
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
          const QString name = call.value(QStringLiteral("function")).toObject()
                                   .value(QStringLiteral("name")).toString();
          const QJsonObject args = QJsonDocument::fromJson(
              call.value(QStringLiteral("function")).toObject()
                  .value(QStringLiteral("arguments")).toString().toUtf8()).object();
          state->response->write(sseEvent(QJsonObject{
              {QStringLiteral("lazycoder_event"), QStringLiteral("tool")},
              {QStringLiteral("name"), name},
              {QStringLiteral("status"), QStringLiteral("running")}}));
          bool ok = false;
          const QString output = builtins_.handles(name)
              ? builtins_.call(name, args, state->userId, &ok)
              : mcp_.callTool(name, args, &ok);
          state->response->write(sseEvent(QJsonObject{
              {QStringLiteral("lazycoder_event"), QStringLiteral("tool")},
              {QStringLiteral("name"), name},
              {QStringLiteral("status"), ok ? QStringLiteral("completed") : QStringLiteral("failed")},
              {QStringLiteral("output"), output.left(300)}}));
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

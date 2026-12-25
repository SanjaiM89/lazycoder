#include "clioptions.h"

#ifndef LAZYCODER_VERSION
#define LAZYCODER_VERSION "dev"
#endif

namespace lazycoder {
namespace {

bool isEngine(const QString &value)
{
  return value == QStringLiteral("local") || value == QStringLiteral("claude")
      || value == QStringLiteral("opencode") || value == QStringLiteral("antigravity")
      || value == QStringLiteral("lazyharness") || value == QStringLiteral("langchain") // migration aliases
      || value == QStringLiteral("cli");
}

bool isEffort(const QString &value)
{
  return value == QStringLiteral("auto") || value == QStringLiteral("minimal")
      || value == QStringLiteral("low") || value == QStringLiteral("medium")
      || value == QStringLiteral("high") || value == QStringLiteral("xhigh")
      || value == QStringLiteral("max");
}

bool takeValue(const QStringList &args, int &i, QString *value, CliOptions *out, const QString &option)
{
  if (i + 1 >= args.size()) {
    out->error = QStringLiteral("%1 needs a value").arg(option);
    return false;
  }
  *value = args.at(++i);
  return true;
}

} // namespace

CliOptions parseCliOptions(const QStringList &args)
{
  CliOptions out;
  QStringList positional;
  for (int i = 0; i < args.size(); ++i) {
    const QString arg = args.at(i);
    if (arg == QStringLiteral("--")) {
      for (++i; i < args.size(); ++i) positional.append(args.at(i));
      break;
    }
    if (arg == QStringLiteral("-h") || arg == QStringLiteral("--help")) {
      out.showHelp = true;
    } else if (arg == QStringLiteral("-V") || arg == QStringLiteral("--version")) {
      out.showVersion = true;
    } else if (arg == QStringLiteral("-w") || arg == QStringLiteral("--workspace")) {
      if (!takeValue(args, i, &out.workspace, &out, arg)) return out;
    } else if (arg.startsWith(QStringLiteral("--workspace="))) {
      out.workspace = arg.mid(QStringLiteral("--workspace=").size());
    } else if (arg == QStringLiteral("--model")) {
      if (!takeValue(args, i, &out.model, &out, arg)) return out;
    } else if (arg.startsWith(QStringLiteral("--model="))) {
      out.model = arg.mid(QStringLiteral("--model=").size());
    } else if (arg == QStringLiteral("--engine")) {
      if (!takeValue(args, i, &out.engine, &out, arg)) return out;
    } else if (arg.startsWith(QStringLiteral("--engine="))) {
      out.engine = arg.mid(QStringLiteral("--engine=").size());
    } else if (arg == QStringLiteral("--effort")) {
      if (!takeValue(args, i, &out.effort, &out, arg)) return out;
    } else if (arg.startsWith(QStringLiteral("--effort="))) {
      out.effort = arg.mid(QStringLiteral("--effort=").size());
    } else if (arg == QStringLiteral("-p") || arg == QStringLiteral("--print")) {
      out.printMode = true;
      // The prompt is the next argument unless it is itself an option.
      if (i + 1 < args.size() && !args.at(i + 1).startsWith(QStringLiteral("-"))) {
        out.prompt = args.at(++i);
      } else if (i + 1 >= args.size()) {
        out.error = QStringLiteral("-p/--print needs a prompt");
        return out;
      }
    } else if (arg.startsWith(QStringLiteral("--print="))) {
      out.printMode = true;
      out.prompt = arg.mid(QStringLiteral("--print=").size());
    } else if (arg == QStringLiteral("-c") || arg == QStringLiteral("--continue")) {
      out.continueLast = true;
    } else if (arg == QStringLiteral("--resume")) {
      out.hasResume = true;
      if (i + 1 < args.size() && !args.at(i + 1).startsWith(QStringLiteral("-"))) {
        out.resumeId = args.at(++i);
      }
    } else if (arg.startsWith(QStringLiteral("--resume="))) {
      out.hasResume = true;
      out.resumeId = arg.mid(QStringLiteral("--resume=").size());
    } else if (arg == QStringLiteral("--plain")) {
      out.plain = true;
    } else if (arg == QStringLiteral("--doctor")) {
      out.doctor = true;
    } else if (arg == QStringLiteral("--api-key")) {
      if (!takeValue(args, i, &out.apiKey, &out, arg)) return out;
    } else if (arg.startsWith(QStringLiteral("--api-key="))) {
      out.apiKey = arg.mid(QStringLiteral("--api-key=").size());
    } else if (arg == QStringLiteral("--base-url")) {
      if (!takeValue(args, i, &out.baseUrl, &out, arg)) return out;
    } else if (arg.startsWith(QStringLiteral("--base-url="))) {
      out.baseUrl = arg.mid(QStringLiteral("--base-url=").size());
    } else if (arg == QStringLiteral("--agents")) {
      if (!takeValue(args, i, &out.agentsFile, &out, arg)) return out;
    } else if (arg.startsWith(QStringLiteral("--agents="))) {
      out.agentsFile = arg.mid(QStringLiteral("--agents=").size());
    } else if (arg.startsWith(QStringLiteral("-")) && arg.size() > 1) {
      out.error = QStringLiteral("unknown option: %1").arg(arg);
      return out;
    } else {
      positional.append(arg);
    }
  }

  if (!out.engine.isEmpty()) {
    out.engine = out.engine.toLower();
    if (!isEngine(out.engine)) {
      out.error = QStringLiteral("unknown engine: %1 (local, claude, opencode, antigravity, cli)")
                      .arg(out.engine);
      return out;
    }
  }
  if (!out.effort.isEmpty()) {
    out.effort = out.effort.toLower();
    if (!isEffort(out.effort)) {
      out.error = QStringLiteral("unknown effort: %1 (auto, minimal, low, medium, high, xhigh, max)")
                      .arg(out.effort);
      return out;
    }
  }
  if (!positional.isEmpty()) {
    const QString joined = positional.join(QLatin1Char(' '));
    out.prompt = out.prompt.isEmpty() ? joined : out.prompt + QLatin1Char(' ') + joined;
  }
  if (out.printMode && out.prompt.isEmpty()) {
    out.error = QStringLiteral("-p/--print needs a prompt");
  }
  return out;
}

QString cliVersionText()
{
  return QStringLiteral("lazycode %1").arg(QStringLiteral(LAZYCODER_VERSION));
}

QString cliHelpText()
{
  const QString text = QStringLiteral(
      "%1\n"
      "\n"
      "LazyCode terminal client: the same agent loop, tools, engines, vault,\n"
      "settings and sessions as the LazyCode desktop app, in your terminal.\n"
      "By default it talks to the LazyCode models (unlimited house models via\n"
      "the OpenCode engine); Claude, OpenCode, Antigravity and custom\n"
      "OpenAI-compatible or Anthropic endpoints are supported the same way.\n"
      "\n"
      "Usage: lazycode [options] [initial prompt]\n"
      "\n"
      "Options:\n"
      "  -w, --workspace <path>   Project folder (default: last project or cwd)\n"
      "      --engine <name>      opencode | local | claude | antigravity | cli\n"
      "      --model <id>         Model id for the engine/endpoint\n"
      "      --effort <level>     auto | minimal | low | medium | high | xhigh | max\n"
      "      --base-url <url>     Model endpoint (default: LazyCode proxy)\n"
      "      --api-key <key>      API key for a custom endpoint (stored in vault)\n"
      "      --agents <file.json>  Session-only agent definitions for the Agent tool\n"
      "  -p, --print <prompt>     Run one prompt, print the reply, exit\n"
      "  -c, --continue           Resume the last session in this workspace\n"
      "      --resume [id]        Resume a session (picker when id omitted)\n"
      "      --plain              Line-oriented front-end (no full-screen TUI)\n"
      "      --doctor             Print engine/endpoint/vault diagnostics, exit\n"
      "  -V, --version            Show version\n"
      "  -h, --help               Show this help\n"
      "\n"
      "In the TUI: Enter sends, Shift+Enter inserts a newline, Ctrl+C stops\n"
      "the turn, Ctrl+R toggles reasoning, /help lists slash commands.\n"
      "Environment: LAZYCODER_USER_DATA (profile override, as in the GUI app).\n");
  return text.arg(cliVersionText());
}

} // namespace lazycoder

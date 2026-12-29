#include "ide/core/Logger.h"

Q_LOGGING_CATEGORY(g_lcCore, "viginity.core")
Q_LOGGING_CATEGORY(g_lcEditor, "viginity.editor")
Q_LOGGING_CATEGORY(g_lcAgent, "viginity.agent")
Q_LOGGING_CATEGORY(g_lcLsp, "viginity.lsp")
Q_LOGGING_CATEGORY(g_lcGit, "viginity.git")
Q_LOGGING_CATEGORY(g_lcExt, "viginity.ext")

const QLoggingCategory &lcCore() { return g_lcCore(); }
const QLoggingCategory &lcEditor() { return g_lcEditor(); }
const QLoggingCategory &lcAgent() { return g_lcAgent(); }
const QLoggingCategory &lcLsp() { return g_lcLsp(); }
const QLoggingCategory &lcGit() { return g_lcGit(); }
const QLoggingCategory &lcExt() { return g_lcExt(); }

#include "ide/core/Logger.h"

Q_LOGGING_CATEGORY(g_lcCore, "lazycoder.ide.core")
Q_LOGGING_CATEGORY(g_lcEditor, "lazycoder.ide.editor")
Q_LOGGING_CATEGORY(g_lcLsp, "lazycoder.ide.lsp")
Q_LOGGING_CATEGORY(g_lcGit, "lazycoder.ide.git")
Q_LOGGING_CATEGORY(g_lcExt, "lazycoder.ide.ext")

const QLoggingCategory &lcCore() { return g_lcCore(); }
const QLoggingCategory &lcEditor() { return g_lcEditor(); }
const QLoggingCategory &lcLsp() { return g_lcLsp(); }
const QLoggingCategory &lcGit() { return g_lcGit(); }
const QLoggingCategory &lcExt() { return g_lcExt(); }

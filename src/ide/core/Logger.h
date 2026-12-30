#pragma once
#include <QLoggingCategory>

// One channel per subsystem. Use: qCInfo(lcEditor) << ...;
// Enable via QT_LOGGING_RULES="lazycoder.ide.*=true".
extern const QLoggingCategory &lcCore();
extern const QLoggingCategory &lcEditor();
extern const QLoggingCategory &lcLsp();
extern const QLoggingCategory &lcGit();
extern const QLoggingCategory &lcExt();

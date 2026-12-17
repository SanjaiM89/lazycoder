// Clipboard image access for the terminal client.
//
// The CLI runs on QCoreApplication, so QClipboard (QtGui, needs a GUI app and
// a platform plugin) is unavailable. The desktop app pastes a QImage straight
// out of the mime data; the CLI mirrors that by asking the system clipboard
// through the platform tools: wl-paste (Wayland), xclip (X11/XWayland),
// pngpaste (macOS) or PowerShell (Windows).
#pragma once

#include <QByteArray>
#include <QString>

namespace lazycoder {

// Reads an image from the system clipboard into `bytes` with its mime type
// (image/png, image/jpeg, …). Returns false and fills `error` with a short
// user-facing message when the clipboard has no image or no tool is present.
bool readClipboardImage(QByteArray *bytes, QString *mime, QString *error = nullptr);

} // namespace lazycoder

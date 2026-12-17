// LazyCoder website sign-in for the terminal client: same loopback browser
// flow as the desktop auth window (the site redirects to
// http://127.0.0.1:<port>/auth/callback?state=<nonce> with the token), plus
// the JWT identity helpers shared with the GUI profile.
#pragma once

#include "core/settings.h"

#include <QObject>
#include <QUrl>

class QTcpServer;
class QTimer;

namespace lazycoder {

bool parseLoopbackAuthCallbackCli(const QUrl &url, const QString &expectedState, QString *token);
bool decodeWebsiteTokenIdentityCli(const QString &token, QString *name, QString *email,
                                   QString *photoUrl);
void applyWebsiteTokenIdentityCli(AppSettings &settings, bool overwrite);
QString websiteSignInUrl(int port, const QString &nonce);

class WebsiteSignIn : public QObject {
  Q_OBJECT
public:
  explicit WebsiteSignIn(QObject *parent = nullptr);
  ~WebsiteSignIn() override;

  // Start listening; emits ready(url) once the callback URL is known, then
  // succeeded(token) or failed(message). 5-minute timeout like the GUI flow.
  void start();
  void cancel();
  bool active() const { return active_; }
  QUrl url() const { return url_; }

signals:
  void ready(const QUrl &url);
  void succeeded(const QString &token);
  void failed(const QString &message);

private:
  void handleConnection();
  QTcpServer *server_ = nullptr;
  QTimer *timeout_ = nullptr;
  QString nonce_;
  QUrl url_;
  bool active_ = false;
};

} // namespace lazycoder

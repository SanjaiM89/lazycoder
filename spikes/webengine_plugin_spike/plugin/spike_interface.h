#pragma once

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariant>
#include <QWidget>
#include <functional>

// Tiny interface used by the Part 1 spike. The host only knows this header,
// so it never includes or links any Qt WebEngine header/library.
class BrowserSpikeInterface
{
public:
  virtual ~BrowserSpikeInterface() = default;

  // Called before any WebEngine object is created. The plugin points the
  // helper, resources, locales and helper library search path at this folder.
  virtual void setInstallDir(const QString &dir) = 0;

  virtual QWidget *createView(QWidget *parent) = 0;
  virtual void load(const QUrl &url) = 0;
  virtual bool isLoading() const = 0;
  virtual QString title() const = 0;
  virtual void runJavaScript(const QString &script,
                             std::function<void(const QVariant &)> done) = 0;
  virtual void setLoadFinishedCallback(std::function<void(bool)> done) = 0;
  virtual void setTitleChangedCallback(std::function<void(const QString &)> done) = 0;
  virtual void teardown() = 0;
};

#define BrowserSpikeInterface_iid "sh.freecode.LazyCoder.BrowserSpike/1.0"
Q_DECLARE_INTERFACE(BrowserSpikeInterface, BrowserSpikeInterface_iid)

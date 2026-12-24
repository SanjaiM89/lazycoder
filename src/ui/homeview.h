// Centered welcome screen: hero title, composer, suggestion cards and the
// project/model meta row, over the masked wallpaper and soft glows.
#pragma once

#include <QJsonArray>
#include <QWidget>

class QLabel;

namespace lazycoder {

class Composer;

class HomeView : public QWidget {
  Q_OBJECT
public:
  explicit HomeView(QWidget *parent = nullptr);

  Composer *composer() const { return composer_; }
  void setWorkspace(const QString &path);
  void setModel(const QString &label, bool connected);
  void setBusy(bool busy);
  void setCompact(bool compact);
  void setSendKey(const QString &sendKey);
  void setAnimationsEnabled(bool enabled) { animations_ = enabled; }
  void focusInput();

signals:
  void submitted(const QString &content, const QString &mode, const QJsonArray &attachments);
  void projectRequested();
  void modelRequested();

protected:
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void showEvent(QShowEvent *event) override;

private:
  void paintBackdrop(QPainter &painter);
  void updateHint();
  QWidget *hero_ = nullptr;
  Composer *composer_ = nullptr;
  QWidget *inner_ = nullptr;
  QWidget *metaProject_ = nullptr;
  QLabel *hintLabel_ = nullptr;
  QWidget *metaModel_ = nullptr;
  QVector<QWidget *> suggestions_;
  QWidget *suggestionsHost_ = nullptr;
  QImage maskedArt_;
  QString workspace_;
  bool compact_ = false;
  QString sendKey_ = QStringLiteral("enter");
  bool animations_ = true;
  bool animated_ = false;
};

} // namespace lazycoder

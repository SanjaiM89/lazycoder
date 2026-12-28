// Inbox overlay: tasks waiting for approval and recently finished tasks.
// Rows carry an icon and a status word, never colour alone.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QWidget>

#include <functional>

class QLabel;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace lazycoder {

class InboxPanel : public QWidget {
  Q_OBJECT
public:
  explicit InboxPanel(QWidget *parent = nullptr);

  void setTasks(const QJsonArray &tasks, const QString &filter);
  void setMessage(const QString &message);
  void setFilter(const QString &filter);
  QString filter() const { return filter_; }

  std::function<void(const QString &filter)> onFilter;
  std::function<void(const QJsonObject &task)> onOpenTask;
  std::function<void(const QJsonObject &task)> onCancelTask;
  std::function<void()> onStopAll;
  std::function<void()> onClose;

protected:
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  QRectF cardRect() const;
  void rebuild();
  void updateChips();

  QWidget *card_ = nullptr;
  QLabel *title_ = nullptr;
  QLabel *summary_ = nullptr;
  QLabel *message_ = nullptr;
  QScrollArea *scroll_ = nullptr;
  QWidget *list_ = nullptr;
  QVBoxLayout *listLayout_ = nullptr;
  QPushButton *waitingChip_ = nullptr;
  QPushButton *finishedChip_ = nullptr;
  QPushButton *allChip_ = nullptr;
  QJsonArray tasks_;
  QString filter_ = QStringLiteral("inbox");
  QString messageText_;
};

} // namespace lazycoder

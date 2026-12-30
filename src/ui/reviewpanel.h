// Antigravity-style Review / Code Changes panel:
// - Top bar: "For Turn" filter pill (with × to view all), primary "Commit ▾"
//   split button (Commit / Amend / Push), overflow menu, Search toggle, and
//   "Agent Edits" file list toggle.
// - Inline Find bar: case-sensitive (Aa), whole-word (ab), regex (.*), count,
//   prev/next navigation.
// - Scrollable stack of collapsible file diff cards with syntax tinting,
//   word-level intra-line highlights, expandable "+N more lines" / "+10" hunk
//   gaps, and inline line commenting ("Leave a comment" -> Cancel / Add Comment).
// - Toggleable right-side "Agent Edits" sidebar to jump straight to any file.
#pragma once

#include "core/conversationstore.h"

#include <QSet>
#include <QString>
#include <QVector>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace lazycoder {

class IconButton;

struct ReviewComment {
  QString id;
  QString path;
  int lineNo = 0;
  QString lineCode;
  QString text;
};

class ReviewPanel : public QWidget {
  Q_OBJECT
public:
  explicit ReviewPanel(QWidget *parent = nullptr);

  void setWorkspace(const QString &root);
  void setChanges(const QVector<Change> &allChanges,
                  const QVector<Change> &turnChanges = {},
                  const QString &turnLabel = QString(),
                  const QString &focusPath = QString());
  void focusFile(const QString &path);
  QVector<ReviewComment> comments() const { return comments_; }

signals:
  void toastRequested(const QString &message, bool error);
  void sendCommentRequested(const QString &prompt);

protected:
  void keyPressEvent(QKeyEvent *event) override;

private:
  class FileSectionWidget;

  struct SearchHit {
    FileSectionWidget *section = nullptr;
    int rowIndex = -1;
    int start = 0;
    int len = 0;
  };

  void rebuildView();
  void rebuildSidebar();
  void applyForTurnFilter(bool onlyTurn);
  void updateToolbarTheme();
  void toggleSearch(bool open);
  void toggleSidebar(bool open);
  void runSearch();
  void jumpSearch(int delta);
  void showCommitMenu();
  void runCommit(bool amend);
  void runPush();
  void showMoreMenu();
  void setAllCollapsed(bool collapsed);
  void copyAllDiff();
  void addComment(const QString &path, int lineNo, const QString &lineCode, const QString &text);
  void deleteComment(const QString &id);
  void sendCommentToChat(const ReviewComment &comment);

  QString workspace_;
  QVector<Change> allChanges_;
  QVector<Change> turnChanges_;
  QString turnLabel_;
  bool filterTurnOnly_ = false;
  bool sideBySide_ = false;
  QString pendingFocusPath_;
  QSet<QString> collapsedPaths_;
  QVector<ReviewComment> comments_;

  // Toolbar
  QWidget *toolbar_ = nullptr;
  QWidget *turnPill_ = nullptr;
  QLabel *turnTag_ = nullptr;
  QLabel *turnText_ = nullptr;
  IconButton *turnClose_ = nullptr;
  QWidget *commitGroup_ = nullptr;
  QPushButton *commitBtn_ = nullptr;
  QPushButton *commitDropBtn_ = nullptr;
  IconButton *moreBtn_ = nullptr;
  IconButton *searchBtn_ = nullptr;
  IconButton *filesBtn_ = nullptr;

  // Find bar
  QWidget *findBar_ = nullptr;
  QLineEdit *findEdit_ = nullptr;
  QPushButton *caseBtn_ = nullptr;
  QPushButton *wordBtn_ = nullptr;
  QPushButton *regexBtn_ = nullptr;
  QLabel *findCount_ = nullptr;
  bool matchCase_ = false;
  bool wholeWord_ = false;
  bool useRegex_ = false;
  QVector<SearchHit> searchHits_;
  int searchIndex_ = -1;

  // Body
  QScrollArea *scroll_ = nullptr;
  QWidget *sectionsHost_ = nullptr;
  QVBoxLayout *sectionsLayout_ = nullptr;
  QVector<FileSectionWidget *> sections_;

  // Right "Agent Edits" sidebar
  QWidget *editsSidebar_ = nullptr;
  QVBoxLayout *editsLayout_ = nullptr;
};

} // namespace lazycoder

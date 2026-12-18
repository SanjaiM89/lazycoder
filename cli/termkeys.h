// Incremental terminal keyboard decoder: turns raw stdin bytes (arrow keys,
// CSI/SS3 sequences, bracketed paste, SGR mouse wheel reports, split UTF-8)
// into structured key events for the TUI front-end. Pure logic, unit-tested
// without a tty.
#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace lazycoder {

struct KeyEvent {
  enum class Kind {
    Char, // printable text (text holds the characters)
    Enter,
    Ctrl, // ctrl holds the letter/symbol ('a'..'z', '[', '\\', ']', '^', '_', ' ')
    Backspace,
    Delete,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    PageUp,
    PageDown,
    Tab,
    BackTab,
    Escape,
    Paste, // bracketed paste payload in text
    MouseWheelUp,
    MouseWheelDown,
    MousePress,   // button pressed at (x, y)
    MouseDrag,    // pointer moved with a button held
    MouseRelease, // button released
    Unknown,
  };
  Kind kind = Kind::Unknown;
  QString text;
  char ctrl = 0;
  bool alt = false;
  bool shift = false;
  bool control = false; // Ctrl+arrow/function via CSI modifier parameter
  int x = 0;            // mouse: 1-based terminal column
  int y = 0;            // mouse: 1-based terminal row
  int button = 0;       // mouse: 0 left, 1 middle, 2 right
};

class KeyDecoder {
public:
  // Feed one read chunk; returns every complete event it contains. Partial
  // escape sequences and split UTF-8 characters are held for the next call.
  QVector<KeyEvent> feed(const QByteArray &bytes);
  // Resolve a lone pending ESC (the user pressed Escape and nothing followed
  // within the quiet window). Call from a short timer when input goes idle.
  QVector<KeyEvent> flushPending();

  void reset()
  {
    buffer_.clear();
    state_ = State::Ground;
  }

private:
  enum class State { Ground, Esc, Csi, Ss3, Paste };
  State state_ = State::Ground;
  QByteArray buffer_;
};

// Approximate terminal cell width of one code point (0 for combining marks,
// 2 for wide CJK/fullwidth ranges, 1 otherwise).
int cliCharWidth(char32_t codePoint);
int cliTextWidth(const QString &text);

} // namespace lazycoder

#include "termkeys.h"

#include <QChar>

namespace lazycoder {
namespace {

bool isCsiFinal(uchar c)
{
  return c >= 0x40 && c <= 0x7e;
}

int utf8Length(uchar lead)
{
  if (lead < 0x80) return 1;
  if ((lead & 0xe0) == 0xc0) return 2;
  if ((lead & 0xf0) == 0xe0) return 3;
  if ((lead & 0xf8) == 0xf0) return 4;
  return 0;
}

} // namespace

int cliCharWidth(char32_t cp)
{
  if (cp == 0) return 0;
  if (cp < 0x20 || (cp >= 0x7f && cp < 0xa0)) return 0;
  // Combining marks, variation selectors, ZWJ, and emoji skin-tone modifiers.
  if ((cp >= 0x300 && cp <= 0x36f) || cp == 0x200b || cp == 0x200d
      || (cp >= 0xfe00 && cp <= 0xfe0f) || (cp >= 0x1f3fb && cp <= 0x1f3ff)) {
    return 0;
  }
  // Wide CJK / fullwidth ranges (approximation sufficient for layout).
  if ((cp >= 0x1100 && cp <= 0x115f) || (cp >= 0x2e80 && cp <= 0xa4cf)
      || (cp >= 0xac00 && cp <= 0xd7a3) || (cp >= 0xf900 && cp <= 0xfaff)
      || (cp >= 0xfe30 && cp <= 0xfe6f) || (cp >= 0xff00 && cp <= 0xff60)
      || (cp >= 0x1f300 && cp <= 0x1faff) || (cp >= 0x20000 && cp <= 0x3fffd)) {
    return 2;
  }
  return 1;
}

int cliTextWidth(const QString &text)
{
  int width = 0;
  for (int i = 0; i < text.size(); ++i) {
    const QChar ch = text.at(i);
    char32_t cp = ch.unicode();
    if (ch.isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate()) {
      cp = QChar::surrogateToUcs4(ch, text.at(i + 1));
      ++i;
    }
    width += cliCharWidth(cp);
  }
  return width;
}

QVector<KeyEvent> KeyDecoder::feed(const QByteArray &bytes)
{
  QVector<KeyEvent> events;
  buffer_.append(bytes);
  static const QByteArray pasteEnd = QByteArrayLiteral("\x1b[201~");
  int pos = 0;

  while (pos < buffer_.size()) {
    const int avail = buffer_.size() - pos;
    if (state_ == State::Paste) {
      const int end = buffer_.indexOf(pasteEnd, pos);
      if (end < 0) {
        // Keep the tail: it may hold a split terminator.
        if (avail > 1024 * 1024) {
          const int keep = pasteEnd.size();
          KeyEvent event;
          event.kind = KeyEvent::Kind::Paste;
          event.text = QString::fromUtf8(buffer_.constData() + pos, avail - keep);
          events.append(event);
          pos = buffer_.size() - keep;
        }
        break;
      }
      KeyEvent event;
      event.kind = KeyEvent::Kind::Paste;
      event.text = QString::fromUtf8(buffer_.constData() + pos, end - pos);
      events.append(event);
      pos = end + pasteEnd.size();
      state_ = State::Ground;
      continue;
    }

    if (state_ == State::Esc) {
      const uchar c = uchar(buffer_.at(pos));
      if (c == '[') {
        ++pos;
        state_ = State::Csi;
        continue;
      }
      if (c == 'O') {
        ++pos;
        state_ = State::Ss3;
        continue;
      }
      if (c == '\r') {
        // ESC CR = Alt+Enter (some terminals send Shift+Enter this way);
        // the editor treats Alt+Enter as a newline like Shift+Enter.
        ++pos;
        state_ = State::Ground;
        KeyEvent event;
        event.kind = KeyEvent::Kind::Enter;
        event.alt = true;
        events.append(event);
        continue;
      }
      // Alt + key: decode one character (possibly UTF-8) as modified input.
      const int len = utf8Length(c);
      if (len == 0) {
        ++pos;
        state_ = State::Ground;
        continue;
      }
      if (avail < len) break; // wait for the rest of the character
      KeyEvent event;
      event.kind = KeyEvent::Kind::Char;
      event.alt = true;
      event.text = QString::fromUtf8(buffer_.constData() + pos, len);
      pos += len;
      state_ = State::Ground;
      events.append(event);
      continue;
    }

    if (state_ == State::Ss3) {
      const uchar c = uchar(buffer_.at(pos++));
      state_ = State::Ground;
      KeyEvent event;
      switch (c) {
      case 'A': event.kind = KeyEvent::Kind::Up; break;
      case 'B': event.kind = KeyEvent::Kind::Down; break;
      case 'C': event.kind = KeyEvent::Kind::Right; break;
      case 'D': event.kind = KeyEvent::Kind::Left; break;
      case 'H': event.kind = KeyEvent::Kind::Home; break;
      case 'F': event.kind = KeyEvent::Kind::End; break;
      default: event.kind = KeyEvent::Kind::Unknown; break;
      }
      events.append(event);
      continue;
    }

    if (state_ == State::Csi) {
      int finalIndex = -1;
      for (int i = pos; i < buffer_.size(); ++i) {
        if (isCsiFinal(uchar(buffer_.at(i)))) {
          finalIndex = i;
          break;
        }
      }
      if (finalIndex < 0) {
        // Bound malformed/truncated CSI sequences so input never wedges or grows unboundedly.
        if (avail > 256) {
          pos = buffer_.size();
          state_ = State::Ground;
        }
        break;
      }
      const QByteArray params = buffer_.mid(pos, finalIndex - pos);
      const uchar finalByte = uchar(buffer_.at(finalIndex));
      pos = finalIndex + 1;
      state_ = State::Ground;

      KeyEvent event;
      if (params.startsWith('<')) {
        // SGR mouse report: <button;x;y followed by M (press/motion) or
        // m (release). Low bits carry the button, 32 = motion, 64 = wheel.
        const QString body = QString::fromLatin1(params.mid(1));
        const QStringList parts = body.split(QLatin1Char(';'));
        const int code = parts.value(0).toInt();
        event.x = parts.value(1).toInt();
        event.y = parts.value(2).toInt();
        if ((finalByte == 'M' || finalByte == 'm') && (code & 64)) {
          event.kind = (code & 1) ? KeyEvent::Kind::MouseWheelDown : KeyEvent::Kind::MouseWheelUp;
        } else if (finalByte == 'M') {
          event.kind = (code & 32) ? KeyEvent::Kind::MouseDrag : KeyEvent::Kind::MousePress;
          event.button = code & 3;
        } else if (finalByte == 'm') {
          event.kind = KeyEvent::Kind::MouseRelease;
          event.button = code & 3;
        }
        events.append(event);
        continue;
      }
      if (params.isEmpty() && finalByte == 'M' && pos < buffer_.size()) {
        // Legacy X10 mouse report: ESC [ M + 3 payload bytes.
        if (buffer_.size() - pos < 3) {
          // Not enough bytes arrived with this chunk; the payload bytes are
          // indistinguishable from keys, so drop the report rather than
          // misparse. SGR (the '<' form) is what modern terminals send.
          pos = buffer_.size();
        } else {
          const int button = uchar(buffer_.at(pos)) - 32;
          pos += 3;
          if (button & 64) {
            event.kind = (button & 1) ? KeyEvent::Kind::MouseWheelDown
                                       : KeyEvent::Kind::MouseWheelUp;
          }
        }
        events.append(event);
        continue;
      }
      // xterm modifier parameter: 1 + shift(1) + alt(2) + ctrl(4).
      {
        const int mod = QString::fromLatin1(params).section(QLatin1Char(';'), 1, 1).toInt();
        if (mod > 1) {
          const int bits = mod - 1;
          event.shift = bits & 1;
          event.alt = bits & 2;
          event.control = bits & 4;
        }
      }
      switch (finalByte) {
      case 'A': event.kind = KeyEvent::Kind::Up; break;
      case 'B': event.kind = KeyEvent::Kind::Down; break;
      case 'C': event.kind = KeyEvent::Kind::Right; break;
      case 'D': event.kind = KeyEvent::Kind::Left; break;
      case 'H': event.kind = KeyEvent::Kind::Home; break;
      case 'F': event.kind = KeyEvent::Kind::End; break;
      case 'Z': event.kind = KeyEvent::Kind::BackTab; break;
      case 'u': {
        // Kitty keyboard protocol: codepoint [;modifiers] u. This is how
        // terminals report Shift+Enter / Ctrl+Enter distinctly.
        const int codePoint = QString::fromLatin1(params).section(QLatin1Char(';'), 0, 0).toInt();
        event.kind = codePoint == 13 ? KeyEvent::Kind::Enter : KeyEvent::Kind::Unknown;
        break;
      }
      case '~': {
        const int code = QString::fromLatin1(params).section(QLatin1Char(';'), 0, 0).toInt();
        if (code == 200) {
          state_ = State::Paste;
          continue;
        }
        if (code == 201) {
          continue; // stray paste-end outside paste mode
        }
        switch (code) {
        case 1:
        case 7: event.kind = KeyEvent::Kind::Home; break;
        case 3: event.kind = KeyEvent::Kind::Delete; break;
        case 4:
        case 8: event.kind = KeyEvent::Kind::End; break;
        case 5: event.kind = KeyEvent::Kind::PageUp; break;
        case 6: event.kind = KeyEvent::Kind::PageDown; break;
        case 27: {
          // xterm modifyOtherKeys (enabled by the TUI): CSI 27;mod;code~
          // reports keys whose modifier would otherwise be lost, e.g.
          // Shift+Enter as 27;2;13~. Modifiers were parsed above.
          const int keyCode = QString::fromLatin1(params).section(QLatin1Char(';'), 2, 2).toInt();
          if (keyCode == 13) event.kind = KeyEvent::Kind::Enter;
          else if (keyCode == 9) event.kind = KeyEvent::Kind::Tab;
          else event.kind = KeyEvent::Kind::Unknown;
          break;
        }
        default: event.kind = KeyEvent::Kind::Unknown; break;
        }
        break;
      }
      default: event.kind = KeyEvent::Kind::Unknown; break;
      }
      events.append(event);
      continue;
    }

    // Ground state.
    const uchar c = uchar(buffer_.at(pos));
    if (c == 0x1b) {
      ++pos;
      if (pos >= buffer_.size()) {
        state_ = State::Esc; // may be a lone Escape; flushPending() resolves it
        break;
      }
      state_ = State::Esc;
      continue;
    }
    if (c == '\r') {
      ++pos;
      // A CRLF pair is one Enter keypress, not two.
      if (pos < buffer_.size() && buffer_.at(pos) == '\n') ++pos;
      KeyEvent event;
      event.kind = KeyEvent::Kind::Enter;
      events.append(event);
      continue;
    }
    if (c == '\n') {
      // Lone LF is Ctrl+J on a raw terminal (Shift+Enter in several
      // terminals); the front-end decides newline vs submit by sendKey.
      ++pos;
      KeyEvent event;
      event.kind = KeyEvent::Kind::Ctrl;
      event.ctrl = 'j';
      events.append(event);
      continue;
    }
    if (c == '\t') {
      ++pos;
      KeyEvent event;
      event.kind = KeyEvent::Kind::Tab;
      events.append(event);
      continue;
    }
    if (c == 0x7f || c == 0x08) {
      ++pos;
      KeyEvent event;
      event.kind = KeyEvent::Kind::Backspace;
      events.append(event);
      continue;
    }
    if (c == 0x00) {
      ++pos;
      KeyEvent event;
      event.kind = KeyEvent::Kind::Ctrl;
      event.ctrl = ' ';
      events.append(event);
      continue;
    }
    if (c < 0x20) {
      ++pos;
      KeyEvent event;
      event.kind = KeyEvent::Kind::Ctrl;
      event.ctrl = char('a' + c - 1);
      if (c == 0x1c) event.ctrl = '\\';
      else if (c == 0x1d) event.ctrl = ']';
      else if (c == 0x1e) event.ctrl = '^';
      else if (c == 0x1f) event.ctrl = '_';
      events.append(event);
      continue;
    }
    const int len = utf8Length(c);
    if (len == 0) {
      ++pos;
      continue;
    }
    if (avail < len) break; // split character, wait for the rest
    KeyEvent event;
    event.kind = KeyEvent::Kind::Char;
    event.text = QString::fromUtf8(buffer_.constData() + pos, len);
    pos += len;
    events.append(event);
  }
  if (pos >= buffer_.size()) buffer_.clear();
  else if (pos > 0) buffer_.remove(0, pos);
  return events;
}

QVector<KeyEvent> KeyDecoder::flushPending()
{
  QVector<KeyEvent> events;
  if (state_ == State::Esc && buffer_.isEmpty()) {
    KeyEvent event;
    event.kind = KeyEvent::Kind::Escape;
    events.append(event);
    state_ = State::Ground;
  }
  return events;
}

} // namespace lazycoder

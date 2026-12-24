// Terminal-output cleanup for live command streams: strips ANSI escape
// sequences and applies carriage-return progress-bar rewrites.
#pragma once

#include <QChar>
#include <QString>
#include <QStringView>

namespace lazycoder {

class TerminalBuffer {
public:
  void feed(QStringView chunk)
  {
    for (const QChar c : chunk) {
      const ushort u = c.unicode();
      if (state_ == Esc) {
        state_ = u == u'[' ? Csi : u == u']' ? Osc
               : (u >= 0x20 && u <= 0x2f) ? Esc : Normal;
        continue;
      }
      if (state_ == Csi) { if (u >= 0x40 && u <= 0x7e) state_ = Normal; continue; }
      if (state_ == Osc) { if (u == 0x07) state_ = Normal; else if (u == 0x1b) state_ = Esc; continue; }
      if (u == 0x1b) { state_ = Esc; continue; }
      if (u == u'\n') { done_ += line_ + QLatin1Char('\n'); line_.clear(); cr_ = false; continue; }
      if (u == u'\r') { cr_ = true; continue; }
      if (cr_) { line_.clear(); cr_ = false; }
      if (u == u'\b') { line_.chop(1); continue; }
      if (u < 0x20 && u != u'\t') continue;
      line_ += c;
    }
    if (done_.size() > 180000) done_ = done_.right(150000);
  }
  QString text() const { return done_ + line_; }
  void clear() { done_.clear(); line_.clear(); state_ = Normal; cr_ = false; }

private:
  enum State { Normal, Esc, Csi, Osc };
  State state_ = Normal;
  QString done_, line_;
  bool cr_ = false;
};

} // namespace lazycoder

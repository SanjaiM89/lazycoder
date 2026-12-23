// Apple Human Interface Guidelines (HIG) metrics for the Qt UI.
//
// LazyCoder keeps its own visual identity (the Theme palettes), but layout,
// type and control sizing follow the HIG's foundations so the app feels at
// home on Apple platforms and stays consistent everywhere:
//
//  - Layout: the 8-point grid (with a 4pt half step) for spacing and padding.
//  - Typography: the macOS text-style ramp (Large Title ... Caption 2).
//  - Controls: pointer targets stay at or above a 24pt floor, with 28pt for
//    comfortable toolbar/row targets (44pt only applies to touch devices).
//  - Motion: short, purposeful transitions (fast/standard/slow).
//
// Colours are NOT part of this module: every colour comes from Theme.
#pragma once

#include <QFont>
#include <QString>

namespace lazycoder::hig {

// Spacing scale: multiples of 4, preferring the 8-point grid.
namespace spacing {
constexpr int xxs = 2;
constexpr int xs = 4;
constexpr int sm = 8;
constexpr int md = 12;
constexpr int lg = 16;
constexpr int xl = 20;
constexpr int xxl = 24;
constexpr int xxxl = 32;
constexpr int huge = 40;
constexpr int giant = 48;
} // namespace spacing

// Corner radii: controls are gently rounded, cards and sheets progressively
// softer, capsules fully round.
namespace radius {
constexpr int small = 4;
constexpr int control = 6;
constexpr int medium = 8;
constexpr int card = 10;
constexpr int sheet = 12;
constexpr int large = 16;
constexpr int pill = 999;
} // namespace radius

// Control and row metrics for pointer-driven desktop UI.
namespace control {
constexpr int mini = 16;
constexpr int small = 20;
constexpr int regular = 24;
constexpr int large = 32;
constexpr int minTarget = 24;        // never go below this for a clickable control
constexpr int comfortableTarget = 28; // toolbar buttons, list rows, icon buttons
constexpr int rowHeight = 28;
constexpr int sidebarRow = 28;
constexpr int sectionSpacing = 24;
} // namespace control

// Durations for reducible motion (see uiAnimationsEnabled()).
namespace motion {
constexpr int fast = 120;
constexpr int standard = 200;
constexpr int slow = 320;
} // namespace motion

// The macOS text styles, in descending prominence.
enum class TextStyle {
  LargeTitle,
  Title1,
  Title2,
  Title3,
  Headline,
  Body,
  Callout,
  Subheadline,
  Footnote,
  Caption1,
  Caption2,
};

struct TypeSpec {
  qreal size = 13;          // logical pixels (the UI's design unit)
  QFont::Weight weight = QFont::Normal;
  qreal tracking = 0;       // em; negative tightens large display text
};

// Metric definition for a text style (size/weight/tracking only).
TypeSpec typeSpec(TextStyle style);

// Ready-to-use font for a text style: uiFont() at the ramp size, with the
// user's window zoom applied.
QFont font(TextStyle style);

// Stable, human-readable name ("Headline", "Body", ...) for docs and tests.
QString styleName(TextStyle style);

} // namespace lazycoder::hig

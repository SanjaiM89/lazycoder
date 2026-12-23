#include "core/hig.h"

#include "core/theme.h"

namespace lazycoder::hig {

namespace {

// macOS text-style ramp. Sizes are logical pixels, matching the rest of the
// UI; weights are the HIG's regular body weight with a semibold Headline.
constexpr TypeSpec kRamp[] = {
    /* LargeTitle  */ {26.0, QFont::Bold, 0.0},
    /* Title1      */ {22.0, QFont::Normal, 0.0},
    /* Title2      */ {17.0, QFont::Normal, 0.0},
    /* Title3      */ {15.0, QFont::Normal, 0.0},
    /* Headline    */ {13.0, QFont::DemiBold, 0.0},
    /* Body        */ {13.0, QFont::Normal, 0.0},
    /* Callout     */ {12.0, QFont::Normal, 0.0},
    /* Subheadline */ {11.0, QFont::Normal, 0.0},
    /* Footnote    */ {10.0, QFont::Normal, 0.0},
    /* Caption1    */ {10.0, QFont::Normal, 0.0},
    /* Caption2    */ {10.0, QFont::Normal, 0.0},
};

constexpr int kRampSize = int(sizeof(kRamp) / sizeof(kRamp[0]));

static_assert(kRampSize == int(TextStyle::Caption2) + 1, "text ramp must cover every style");

} // namespace

TypeSpec typeSpec(TextStyle style)
{
  const int index = int(style);
  if (index < 0 || index >= kRampSize)
    return kRamp[kRampSize - 1];
  return kRamp[index];
}

QFont font(TextStyle style)
{
  const TypeSpec spec = typeSpec(style);
  QFont result = uiFont(spec.size, int(spec.weight));
  if (spec.tracking != 0.0)
    result.setLetterSpacing(QFont::AbsoluteSpacing, spec.tracking * spec.size);
  return result;
}

QString styleName(TextStyle style)
{
  switch (style) {
  case TextStyle::LargeTitle: return QStringLiteral("Large Title");
  case TextStyle::Title1: return QStringLiteral("Title 1");
  case TextStyle::Title2: return QStringLiteral("Title 2");
  case TextStyle::Title3: return QStringLiteral("Title 3");
  case TextStyle::Headline: return QStringLiteral("Headline");
  case TextStyle::Body: return QStringLiteral("Body");
  case TextStyle::Callout: return QStringLiteral("Callout");
  case TextStyle::Subheadline: return QStringLiteral("Subheadline");
  case TextStyle::Footnote: return QStringLiteral("Footnote");
  case TextStyle::Caption1: return QStringLiteral("Caption 1");
  case TextStyle::Caption2: return QStringLiteral("Caption 2");
  }
  return QString();
}

} // namespace lazycoder::hig

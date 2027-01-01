#pragma once

#include <juce_graphics/juce_graphics.h>

namespace mf::theme
{
// ---------------------------------------------------------------------------
// Design Tokens (Relatório Técnico, seção 3.1) — Zero Skeuomorphism
// ---------------------------------------------------------------------------
inline constexpr juce::uint32 kBgDeep          = 0xff111315;
inline constexpr juce::uint32 kSurfaceBase     = 0xff191c20;
inline constexpr juce::uint32 kSurfaceElevated = 0xff24282d;
inline constexpr juce::uint32 kTextPrimary     = 0xffeef0f2;
inline constexpr juce::uint32 kTextMuted       = 0xff9298a1;
inline constexpr juce::uint32 kBrandRhythm     = 0xffe87370;
inline constexpr juce::uint32 kBrandHarmony    = 0xff66a2d9;
inline constexpr juce::uint32 kBrandMelody     = 0xff73c99a;
inline constexpr juce::uint32 kBrandVoice      = 0xffe6c06f;
inline constexpr juce::uint32 kBrandSample     = 0xff9ea7b0;
inline constexpr juce::uint32 kAccent          = 0xffffa14a;
inline constexpr juce::uint32 kActionRecord    = 0xffe35d64;
inline constexpr juce::uint32 kBorderSubtle    = 0xff343a41;
inline constexpr juce::uint32 kStateMute       = 0xffb7836f;

// ---------------------------------------------------------------------------
// Layout: grelha base 8 e área mínima de toque 44x44
// ---------------------------------------------------------------------------
inline constexpr int kGrid     = 8;
inline constexpr int kPad      = 16;
inline constexpr int kRowH     = 48;  // múltiplo de 8 e >= 44
inline constexpr int kMinTouch = 44;

[[nodiscard]] inline juce::Colour col (juce::uint32 argb) noexcept { return juce::Colour (argb); }

/** Cor semântica de cada passo do Wizard (1..5). O passo 5 não tem token próprio. */
[[nodiscard]] inline juce::Colour stepColour (int wizardStep) noexcept
{
    switch (wizardStep)
    {
        case 1:  return col (kBrandRhythm);
        case 2:  return col (kBrandHarmony);
        case 3:  return col (kBrandMelody);
        case 4:  return col (kBrandVoice);
        default: return col (kTextPrimary);
    }
}

/** Fonte compatível com JUCE 7 e 8 (FontOptions é novo no 8). */
[[nodiscard]] inline juce::Font makeFont (float height, bool bold = false)
{
   #if JUCE_MAJOR_VERSION >= 8
    return juce::Font (juce::FontOptions (height, bold ? juce::Font::bold : juce::Font::plain));
   #else
    return juce::Font (height, bold ? juce::Font::bold : juce::Font::plain);
   #endif
}

/** Converte literal UTF-8 (com acentos) em juce::String sem violar as asserções de ASCII. */
[[nodiscard]] inline juce::String txt (const char* utf8) { return juce::String::fromUTF8 (utf8); }

} // namespace mf::theme

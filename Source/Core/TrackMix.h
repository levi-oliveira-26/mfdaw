#pragma once

namespace mf::mix
{
// ---------------------------------------------------------------------------
// Mudo / Solo por faixa (Vertical Slice 14) — regra pura, sem JUCE.
//
// Comporta-se como numa mesa de mixagem:
//   - MUDO silencia a faixa.
//   - SOLO deixa soar SÓ as faixas em solo; todas as outras ficam em silêncio.
//   - Várias faixas podem estar em solo ao mesmo tempo.
//   - Solo vence Mudo na MESMA faixa (ativar Solo numa faixa silenciada a traz de volta).
// Calculado na Message Thread; a audio thread só recebe o ganho final pela fila SPSC.
// ---------------------------------------------------------------------------

[[nodiscard]] constexpr bool isAudible (bool muted, bool solo, bool anyTrackSolo) noexcept
{
    return solo || (! muted && ! anyTrackSolo);
}

/** Ganho (permille 0..2000) que a engine deve usar: o do fader, ou 0 se a faixa não soa. */
[[nodiscard]] constexpr int effectiveGainPermille (int faderPermille, bool muted, bool solo, bool anyTrackSolo) noexcept
{
    return isAudible (muted, solo, anyTrackSolo) ? faderPermille : 0;
}
} // namespace mf::mix

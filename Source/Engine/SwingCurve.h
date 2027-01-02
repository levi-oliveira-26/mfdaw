#pragma once

#include <algorithm>
#include <cmath>

namespace mf::swing
{
// ---------------------------------------------------------------------------
// Swing (atraso dos passos ímpares) — regra pura, sem JUCE, segura para a audio thread.
//
// O knob vai de 0 a 1. Uma resposta LINEAR é difícil de perceber no começo do curso:
// 10% do knob atrasaria só 5% de um passo (~6 ms a 120 BPM), abaixo do que o ouvido
// nota como "balanço". A curva abaixo é côncava (2a - a²): responde já no início
// (10% -> 19% do máximo) e suaviza perto do fim, sem mudar os extremos (0 e 1).
// ---------------------------------------------------------------------------

/** Quanto do atraso máximo o knob aplica (0..1). Monotônica; curve(0)=0, curve(1)=1. */
[[nodiscard]] constexpr float curve (float amount) noexcept
{
    const float a = amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount);
    return 2.0f * a - a * a;
}

/** O atraso máximo é meio passo (razão 3:1, o "swing máximo" clássico de bateria eletrônica). */
inline constexpr double kMaxStepFraction = 0.5;

/** Atraso, em amostras, do passo ímpar para o knob `amount` (0..1). Nunca passa de meio passo. */
[[nodiscard]] inline int offsetSamples (double samplesPerStep, float amount) noexcept
{
    if (! (samplesPerStep > 0.0))
        return 0;

    const double maximum = samplesPerStep * kMaxStepFraction;
    const double wanted = maximum * static_cast<double> (curve (amount));
    return static_cast<int> (std::clamp (std::round (wanted), 0.0, std::floor (maximum)));
}
} // namespace mf::swing

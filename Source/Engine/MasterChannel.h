#pragma once

#include <algorithm>
#include <array>
#include <cstddef>

namespace mf::master
{
// ---------------------------------------------------------------------------
// Canal Master (Vertical Slice 13) — DSP puro, sem JUCE, sem alocação, sem locks.
//
// Extraído do MainProcessor para ser testável sem placa de som. Tudo aqui é seguro
// para a audio thread: só aritmética sobre membros por valor.
// ---------------------------------------------------------------------------

inline constexpr float kLowCrossoverHz  = 150.0f;
inline constexpr float kHighCrossoverHz = 3500.0f;

/** Coeficiente de um filtro de 1 polo (mesma fórmula do Master original), sempre em (0,1). */
[[nodiscard]] inline float onePoleCoefficient (double sampleRate, float cutoffHz) noexcept
{
    const float sr = sampleRate > 0.0 ? static_cast<float> (sampleRate) : 44100.0f;
    return std::clamp (1.0f / (1.0f + sr / cutoffHz), 0.001f, 0.999f);
}

/** "Brilho" 0..1 -> ganho dos agudos. 0.5 é neutro (ganho 1.0); 0 = 0.5x; 1 = 1.5x. */
[[nodiscard]] constexpr float highGainForBrightness (float brightness) noexcept
{
    return 0.5f + (brightness < 0.0f ? 0.0f : (brightness > 1.0f ? 1.0f : brightness));
}

/**
 * Mudo do Master. Regra atual do projeto (decisão do usuário): Solo cancela o Mudo.
 * Centralizada aqui para existir um único lugar (e um teste) se a regra mudar.
 */
[[nodiscard]] constexpr bool isSilenced (bool muted, bool solo) noexcept
{
    return muted && ! solo;
}

struct LimitedSample
{
    float value { 0.0f };
    bool clipped { false };
};

/** Detecta sobrecarga antes do limitador de segurança final. */
[[nodiscard]] inline LimitedSample limitAndDetect (float input) noexcept
{
    return { std::clamp (input, -1.0f, 1.0f), input < -1.0f || input > 1.0f };
}

/**
 * EQ de 3 bandas (graves / médios / agudos) por divisão de 1 polo. Com brilho neutro a soma
 * das bandas reconstrói o sinal exatamente (low + mid + high == entrada).
 * Um objeto por canal: o estado é por valor.
 */
class MasterEq
{
public:
    void prepare (double sampleRate) noexcept
    {
        lowCoefficient = onePoleCoefficient (sampleRate, kLowCrossoverHz);
        highCoefficient = onePoleCoefficient (sampleRate, kHighCrossoverHz);
        reset();
    }

    void reset() noexcept
    {
        lowState = 0.0f;
        highState = 0.0f;
    }

    [[nodiscard]] float process (float input, float brightness) noexcept
    {
        lowState += lowCoefficient * (input - lowState);
        highState += highCoefficient * (input - highState);

        const float low = lowState;
        const float high = input - highState;
        const float mid = input - low - high;
        return low + mid + high * highGainForBrightness (brightness);
    }

private:
    float lowCoefficient { 0.01f };
    float highCoefficient { 0.2f };
    float lowState { 0.0f };
    float highState { 0.0f };
};

/** Suavizador de 1 polo para parâmetros (ganho, brilho): elimina o "zipper noise" ao arrastar o fader. */
class ParamSmoother
{
public:
    void snapTo (float value) noexcept { current = value; }

    [[nodiscard]] float next (float target, float coefficient) noexcept
    {
        current += (target - current) * coefficient;
        return current;
    }

    [[nodiscard]] float value() const noexcept { return current; }

private:
    float current { 0.0f };
};

/** Parâmetros do reverb do Master, em valores de juce::Reverb (sem depender do JUCE aqui). */
struct ReverbSettings
{
    float roomSize { 0.25f };
    float damping { 0.55f };
    float wetLevel { 0.0f };
    float dryLevel { 0.5f };
    float width { 1.0f };
};

/**
 * "Espaço" 0..1 -> reverb. juce::Reverb multiplica o seco por 2 e o molhado por 3 internamente,
 * então dryLevel 0.5 = ganho unitário; com espaço 0 o sinal passa sem alteração de nível.
 */
[[nodiscard]] inline ReverbSettings reverbForSpace (float space) noexcept
{
    const float s = std::clamp (space, 0.0f, 1.0f);
    ReverbSettings r;
    r.roomSize = 0.25f + s * 0.75f;
    r.damping = 0.55f;
    r.wetLevel = s * 0.25f;
    r.dryLevel = 0.5f * (1.0f - s * 0.25f);
    r.width = 1.0f;
    return r;
}
} // namespace mf::master

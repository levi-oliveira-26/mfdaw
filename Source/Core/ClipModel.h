#pragma once

namespace mf
{
// ---------------------------------------------------------------------------
// Clipes da Playlist (Vertical Slice 02) — vocabulário puro, sem JUCE.
//
// As posições dos clipes da Playlist usam passos de 1/16 de compasso.
// O acesso legado em compassos inteiros continua disponível para as superfícies atuais.
// ---------------------------------------------------------------------------

/** Tamanho da Playlist no Slice 02: 16 compassos (a lane é ajustada à largura, sem rolagem horizontal). */
inline constexpr int kPlaylistBars   = 16;
inline constexpr int kStepsPerBar    = 16;
inline constexpr int kPlaylistSteps  = kPlaylistBars * kStepsPerBar;
inline constexpr int kMaxClipsPerTrack = kPlaylistSteps;
inline constexpr int kMinClipBars    = 1;
inline constexpr int kDefaultClipBars = 2;

/** Cópia imutável de um clipe (valor leve, seguro para guardar na UI). */
struct ClipData
{
    int id         { -1 };
    int startBar   { 0 };
    int lengthBars { 0 };
    int takeId { -1 }; // vínculo opcional a um TAKE, usado somente por faixas de Voz e Amostra
    int offsetMs { 0 }; // onde o clipe começa DENTRO do áudio (trim esquerdo / divisão); só clipes com takeId
    int startStep { -1 }; // posição em passos de 1/16 de compasso
    int lengthSteps { 0 }; // duração em passos de 1/16 de compasso

    [[nodiscard]] constexpr bool isValid() const noexcept { return id > 0; }
    [[nodiscard]] constexpr int  endBar() const noexcept  { return startBar + lengthBars; }
    [[nodiscard]] constexpr int  endStep() const noexcept { return startStep + lengthSteps; }
};

namespace clip
{
[[nodiscard]] constexpr bool isValidRange (int startBar, int lengthBars) noexcept
{
    return startBar >= 0 && startBar < kPlaylistBars
           && lengthBars >= kMinClipBars && lengthBars <= kPlaylistBars - startBar;
}

[[nodiscard]] constexpr bool isValidStepRange (int startStep, int lengthSteps) noexcept
{
    return startStep >= 0 && startStep < kPlaylistSteps
           && lengthSteps >= 1 && lengthSteps <= kPlaylistSteps - startStep;
}

[[nodiscard]] constexpr bool overlaps (int startA, int lengthA, int startB, int lengthB) noexcept
{
    return startA < startB + lengthB && startB < startA + lengthA;
}

[[nodiscard]] constexpr bool overlapsSteps (int startA, int lengthA, int startB, int lengthB) noexcept
{
    return startA < startB + lengthB && startB < startA + lengthA;
}

/** Leva o início para dentro do projeto para um clipe de `lengthBars` caber. */
[[nodiscard]] constexpr int clampStart (int startBar, int lengthBars) noexcept
{
    const int latest = kPlaylistBars - (lengthBars < kMinClipBars ? kMinClipBars : lengthBars);
    return startBar < 0 ? 0 : (startBar > latest ? latest : startBar);
}

/** Máscara de bits dos compassos [startBar, startBar+lengthBars); 0 se o intervalo é inválido. */
[[nodiscard]] constexpr int barMaskFor (int startBar, int lengthBars) noexcept
{
    return isValidRange (startBar, lengthBars) ? (((1 << lengthBars) - 1) << startBar) : 0;
}

/** Passos (1/16 de compasso) -> milissegundos no BPM dado (4/4), arredondado; aceita passos negativos. */
[[nodiscard]] constexpr int stepsToMs (int steps, int bpm) noexcept
{
    if (bpm < 1)
        return 0;

    const int magnitude = ((steps < 0 ? -steps : steps) * 15000 + bpm / 2) / bpm;
    return steps < 0 ? -magnitude : magnitude;
}

/** Grava início/fim (em passos) no clipe, mantendo startBar/lengthBars (compassos que ele cobre) em sincronia. */
constexpr void assignSteps (ClipData& c, int startStep, int endStep) noexcept
{
    c.startStep = startStep;
    c.lengthSteps = endStep - startStep;
    c.startBar = startStep / kStepsPerBar;
    c.lengthBars = (endStep + kStepsPerBar - 1) / kStepsPerBar - c.startBar;
}

/** Limite do trim: um áudio tem no máximo 1 hora (TakeModel). */
inline constexpr int kMaxClipOffsetMs = 3'600'000;

/** Duração de um compasso (4/4) em milissegundos arredondados, no BPM dado. */
[[nodiscard]] constexpr int barDurationMs (int bpm) noexcept
{
    return bpm < 1 ? 0 : (240000 + bpm / 2) / bpm;
}

/** Compasso seguinte, com loop ao fim da Playlist. */
[[nodiscard]] constexpr int nextBar (int bar) noexcept
{
    return (bar + 1) % kPlaylistBars;
}

/** Avança normalmente e volta a loopStart ao alcançar o fim do intervalo. */
[[nodiscard]] constexpr int nextBarInLoop (int bar, int loopStart, int loopEnd) noexcept
{
    if (loopStart < 0 || loopStart >= loopEnd || loopEnd > kPlaylistBars)
        return nextBar (bar);

    if (bar >= loopEnd - 1)
        return loopStart;

    return bar + 1;
}

/** O padrão está coberto por um clipe neste compasso? Máscara vazia significa silêncio. */
[[nodiscard]] constexpr bool isBarAudible (int barMask, int bar) noexcept
{
    return barMask != 0 && bar >= 0 && bar < kPlaylistBars && ((barMask >> bar) & 1) != 0;
}
} // namespace clip

} // namespace mf

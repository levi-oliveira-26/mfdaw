#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "Core/ProjectState.h"

namespace mf
{
/** Áudio imutável de uma linha da Bateria. Decodificado fora da audio thread. */
struct AudioSample
{
    AudioSample (juce::AudioBuffer<float>&& source) noexcept
        : buffer (std::move (source))
    {}

    juce::AudioBuffer<float> buffer;
};

/**
 * Entrega, sem locks, das amostras customizadas da Bateria para a audio thread.
 *
 * `std::atomic<std::shared_ptr<T>>` NÃO serve aqui: não é lock-free nas bibliotecas padrão mais
 * usadas (libstdc++/libc++ usam um spinlock interno) e, pior, soltar a última referência dentro da
 * audio thread libera memória (chamada de sistema). Este gerenciador usa o protocolo de
 * "hazard pointer", o mesmo padrão do TakePlayer:
 *
 *   MESSAGE THREAD (dona da memória)     AUDIO THREAD (só lê; sem alocar, sem liberar)
 *   ---------------------------------    ---------------------------------------------
 *   setSample / clearSample              acquire(track): lê o ponteiro publicado, declara
 *     publica o novo ponteiro              "estou usando" (hazard) e confere de novo
 *     aposenta o antigo                  release(track): retira a declaração
 *   collectGarbage                       (1 amostra ativa por linha: o acquire seguinte
 *     libera só o que nenhum hazard        já substitui a anterior, que a engine descartou)
 *     aponta
 *
 * Toda a memória é liberada na Message Thread; a audio thread só executa operações atômicas
 * limitadas (acquire tenta no máximo kMaxAcquireAttempts vezes: wait-free).
 */
class SampleManager final
{
public:
    using SamplePtr = std::shared_ptr<const AudioSample>;

    static constexpr int kMaxAcquireAttempts = 4;

    SampleManager() noexcept
    {
        for (auto& slot : published)
            slot.store (nullptr, std::memory_order_relaxed);
        for (auto& slot : hazards)
            slot.store (nullptr, std::memory_order_relaxed);
    }

    // ---------------- MESSAGE THREAD ----------------

    /** Publica `sample` para a linha `track` (nullptr = volta ao som sintético). */
    void setSample (int track, SamplePtr sample)
    {
        if (! isValid (track))
            return;

        const auto index = static_cast<std::size_t> (track);
        auto previous = std::move (owners[index]);
        owners[index] = std::move (sample);
        published[index].store (owners[index].get(), std::memory_order_seq_cst);

        if (previous != nullptr)
            retired.push_back (std::move (previous));

        collectGarbage();
    }

    void clearSample (int track) { setSample (track, {}); }

    /** Amostra atual da linha (lado dono; use acquire() na audio thread). */
    [[nodiscard]] SamplePtr getSample (int track) const
    {
        return isValid (track) ? owners[static_cast<std::size_t> (track)] : SamplePtr {};
    }

    /** Libera as amostras aposentadas que a audio thread já não usa. Chame de tempos em tempos. */
    void collectGarbage()
    {
        retired.erase (std::remove_if (retired.begin(), retired.end(),
                                       [this] (const SamplePtr& candidate) { return ! isPinned (candidate.get()); }),
                       retired.end());
    }

    /** Quantas amostras aposentadas ainda esperam a audio thread soltá-las (para testes). */
    [[nodiscard]] std::size_t numRetired() const noexcept { return retired.size(); }

    // ---------------- AUDIO THREAD (wait-free, sem alocar, sem liberar) ----------------

    /** Fixa e devolve a amostra da linha, ou nullptr se não houver (ou se ela trocou sem parar). */
    [[nodiscard]] const AudioSample* acquire (int track) noexcept
    {
        if (! isValid (track))
            return nullptr;

        const auto index = static_cast<std::size_t> (track);
        const AudioSample* candidate = published[index].load (std::memory_order_acquire);

        for (int attempt = 0; attempt < kMaxAcquireAttempts; ++attempt)
        {
            hazards[index].store (candidate, std::memory_order_seq_cst);

            const AudioSample* confirmed = published[index].load (std::memory_order_seq_cst);
            if (confirmed == candidate)
                return candidate;   // nullptr também é resposta válida: "sem amostra"

            candidate = confirmed;
        }

        hazards[index].store (nullptr, std::memory_order_release);
        return nullptr;   // trocou sem parar: a engine cai no som sintético neste disparo
    }

    /** A audio thread terminou de usar a amostra da linha. */
    void release (int track) noexcept
    {
        if (isValid (track))
            hazards[static_cast<std::size_t> (track)].store (nullptr, std::memory_order_release);
    }

private:
    [[nodiscard]] static constexpr bool isValid (int track) noexcept { return track >= 0 && track < kNumTracks; }

    [[nodiscard]] bool isPinned (const AudioSample* sample) const noexcept
    {
        for (const auto& hazard : hazards)
            if (hazard.load (std::memory_order_seq_cst) == sample)
                return true;

        return false;
    }

    static_assert (std::atomic<const AudioSample*>::is_always_lock_free, "a troca de ponteiros precisa ser lock-free");

    std::array<SamplePtr, static_cast<std::size_t> (kNumTracks)> owners {};                    // só a Message Thread
    std::vector<SamplePtr> retired;                                                            // só a Message Thread
    std::array<std::atomic<const AudioSample*>, static_cast<std::size_t> (kNumTracks)> published;
    std::array<std::atomic<const AudioSample*>, static_cast<std::size_t> (kNumTracks)> hazards;
};

} // namespace mf

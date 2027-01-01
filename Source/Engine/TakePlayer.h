#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <vector>

#include "Core/ClipModel.h"
#include "Core/TakeModel.h"
#include "Core/TrackType.h"

namespace mf
{
struct TakeBuffer
{
    std::vector<float> samples;
    double sampleRate { 44100.0 };
};

/** Reproduz takes por regiões de clipe sem alocação, bloqueio ou I/O na audio thread. */
class TakePlayer
{
public:
    static constexpr int kSlots = kMaxPlaylistTracks;
    static constexpr int kMaxRegionsPerSlot = kMaxClipsPerTrack;
    static constexpr double kFadeSeconds = 0.005;

    struct Region { int startStep { -1 }; int endStep { -1 }; int takeIndex { -1 }; int offsetMs { 0 }; };

    // Message thread
    void publishTake (int slot, int takeIndex, const TakeBuffer* buffer) noexcept
    {
        if (validSlot (slot) && validTake (takeIndex))
            published[index (slot)][index (takeIndex)].store (buffer, std::memory_order_seq_cst);
    }

    [[nodiscard]] bool isRetired (const TakeBuffer* buffer) const noexcept
    {
        if (buffer == nullptr) return true;
        for (int s = 0; s < kSlots; ++s)
        {
            for (int t = 0; t < kMaxTakesPerTrack; ++t)
                if (published[index (s)][index (t)].load (std::memory_order_seq_cst) == buffer)
                    return false;
            if (hazard[index (s)][0].load (std::memory_order_seq_cst) == buffer
                || hazard[index (s)][1].load (std::memory_order_seq_cst) == buffer)
                return false;
        }
        return true;
    }

    // Audio thread: endStep é exclusivo; takeIndex é o índice na tabela da faixa.
    void setClipRegion (int slot, int regionIndex, int startStep, int endStep, int takeIndex, int offsetMs = 0) noexcept
    {
        if (! validSlot (slot) || regionIndex < 0 || regionIndex >= kMaxRegionsPerSlot)
            return;
        auto& r = regions[regionOffset (slot, regionIndex)];
        if (startStep < 0 || endStep <= startStep || endStep > kPlaylistSteps || ! validTake (takeIndex))
            r = Region {};
        else
            r = { startStep, endStep, takeIndex, offsetMs < 0 ? 0 : offsetMs };
    }

    void clearRegions (int slot) noexcept
    {
        if (! validSlot (slot)) return;
        const auto offset = regionOffset (slot, 0);
        for (int region = 0; region < kMaxRegionsPerSlot; ++region)
            regions[offset + static_cast<std::size_t> (region)] = Region {};
    }

    void beginBlock() noexcept {}

    /** secondsPerStep (> 0): permite entrar no MEIO de um clipe (carga tardia / retomar após pausa) alinhado ao áudio. */
    void triggerStep (int bar, int step, double secondsPerStep = 0.0) noexcept
    {
        if (step < 0 || step >= kStepsPerBar || bar < 0 || bar >= kPlaylistBars) return;
        const int absoluteStep = bar * kStepsPerBar + step;

        for (int s = 0; s < kSlots; ++s)
        {
            auto& voice = voices[index (s)];
            const Region* match = nullptr;
            for (int region = 0; region < kMaxRegionsPerSlot; ++region)
            {
                const auto& r = regions[regionOffset (s, region)];
                if (r.startStep >= 0 && absoluteStep >= r.startStep && absoluteStep < r.endStep)
                { match = &r; break; }
            }

            if (match == nullptr) { voice.target = false; voice.lastStartedRegionStartStep = -1; continue; }
            if (absoluteStep != match->startStep && voice.lastStartedRegionStartStep == match->startStep) continue;

            // Emenda sem estalo: a voz que ainda soa vira "cauda" (fade-out de 5 ms) enquanto a
            // nova entra com fade-in. O ponteiro da cauda é protegido ANTES de o da voz nova ser anunciado.
            if (voice.active && voice.env > 0.0f && voice.buffer != nullptr)
            {
                hazard[index (s)][1].store (voice.buffer, std::memory_order_seq_cst);
                tails[index (s)] = voice;
                tails[index (s)].target = false;
            }

            const TakeBuffer* buffer = acquireBuffer (s, match->takeIndex);
            if (buffer == nullptr || buffer->samples.size() < 2 || buffer->sampleRate <= 0.0)
            {
                voice.target = false;
                voice.active = false;
                voice.buffer = nullptr;
                hazard[index (s)][0].store (nullptr, std::memory_order_seq_cst);
                continue;
            }

            voice.buffer = buffer;
            voice.lastStartedRegionStartStep = match->startStep;
            const double elapsedSeconds = secondsPerStep > 0.0
                                              ? static_cast<double> (absoluteStep - match->startStep) * secondsPerStep : 0.0;
            voice.pos = (static_cast<double> (match->offsetMs) * 0.001 + elapsedSeconds) * buffer->sampleRate;
            voice.env = 0.0f;
            voice.target = true;
            voice.active = true;
        }
    }

    /** Pause/Stop: solta tudo; ao retomar, um clipe em andamento reentra alinhado. */
    void releaseAll() noexcept { for (auto& v : voices) { v.target = false; v.lastStartedRegionStartStep = -1; } }

    [[nodiscard]] float process (double hostSampleRate, const std::array<float, kSlots>& slotGains,
                                 std::array<float, kSlots>* slotOutput = nullptr) noexcept
    {
        if (hostSampleRate <= 0.0) return 0.0f;
        float sum = 0.0f;
        if (slotOutput != nullptr)
            slotOutput->fill (0.0f);

        for (int s = 0; s < kSlots; ++s)
        {
            auto& v = voices[index (s)];
            if (! v.active) continue;
            const float slotSample = processVoice (v, hostSampleRate) * slotGains[index (s)];
            sum += slotSample;
            if (slotOutput != nullptr)
                (*slotOutput)[index (s)] += slotSample;
            if (! v.active)
            {
                v.buffer = nullptr;
                hazard[index (s)][0].store (nullptr, std::memory_order_seq_cst);
            }
        }

        for (int s = 0; s < kSlots; ++s)
        {
            auto& tail = tails[index (s)];
            if (! tail.active) continue;
            const float slotSample = processVoice (tail, hostSampleRate) * slotGains[index (s)];
            sum += slotSample;
            if (slotOutput != nullptr)
                (*slotOutput)[index (s)] += slotSample;
            if (! tail.active)
            {
                tail.buffer = nullptr;
                hazard[index (s)][1].store (nullptr, std::memory_order_seq_cst);
            }
        }
        return sum;
    }

    [[nodiscard]] bool isPlaying (int slot) const noexcept
    {
        return validSlot (slot) && voices[index (slot)].active;
    }

private:
    struct Voice { const TakeBuffer* buffer { nullptr }; double pos { 0.0 }; float env { 0.0f }; int lastStartedRegionStartStep { -1 }; bool target { false }; bool active { false }; };

    [[nodiscard]] const TakeBuffer* acquireBuffer (int slot, int takeIndex) noexcept
    {
        auto& h = hazard[index (slot)][0];
        auto& p = published[index (slot)][index (takeIndex)];
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            const TakeBuffer* candidate = p.load (std::memory_order_seq_cst);
            if (candidate == nullptr) { h.store (nullptr, std::memory_order_seq_cst); return nullptr; }
            h.store (candidate, std::memory_order_seq_cst);
            if (p.load (std::memory_order_seq_cst) == candidate) return candidate;
        }
        h.store (nullptr, std::memory_order_seq_cst);
        return nullptr;
    }

    [[nodiscard]] static float processVoice (Voice& v, double rate) noexcept
    {
        if (v.buffer == nullptr || v.buffer->samples.size() < 2) { v.active = false; v.env = 0.0f; return 0.0f; }
        const float ramp = static_cast<float> (1.0 / (kFadeSeconds * rate));
        v.env = v.target ? (v.env + ramp > 1.0f ? 1.0f : v.env + ramp)
                         : (v.env - ramp < 0.0f ? 0.0f : v.env - ramp);
        const auto& samples = v.buffer->samples;
        const auto i = static_cast<std::size_t> (v.pos);
        if ((! v.target && v.env <= 0.0f) || i + 1 >= samples.size())
        { v.active = false; v.env = 0.0f; return 0.0f; }
        const float frac = static_cast<float> (v.pos - static_cast<double> (i));
        const float sample = samples[i] + (samples[i + 1] - samples[i]) * frac;
        v.pos += v.buffer->sampleRate / rate;
        return sample * v.env;
    }

    [[nodiscard]] static constexpr bool validSlot (int s) noexcept { return s >= 0 && s < kSlots; }
    [[nodiscard]] static constexpr bool validTake (int t) noexcept { return t >= 0 && t < kMaxTakesPerTrack; }
    [[nodiscard]] static constexpr std::size_t index (int n) noexcept { return static_cast<std::size_t> (n); }
    [[nodiscard]] static constexpr std::size_t regionOffset (int slot, int region) noexcept
    {
        return index (slot) * static_cast<std::size_t> (kMaxRegionsPerSlot) + index (region);
    }

    std::array<std::array<std::atomic<const TakeBuffer*>, kMaxTakesPerTrack>, kSlots> published {};
    // [slot][0] = buffer da voz atual; [slot][1] = buffer da cauda (voz anterior em fade-out).
    std::array<std::array<std::atomic<const TakeBuffer*>, 2>, kSlots> hazard {};
    std::unique_ptr<Region[]> regions { std::make_unique<Region[]> (
        static_cast<std::size_t> (kSlots) * static_cast<std::size_t> (kMaxRegionsPerSlot)) };
    std::array<Voice, kSlots> voices {};
    std::array<Voice, kSlots> tails {};   // voz anterior terminando em fade-out (emenda entre clipes)
};
} // namespace mf

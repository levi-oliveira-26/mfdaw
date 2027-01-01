#include <cmath>
#include <juce_core/juce_core.h>

#include "Engine/MasterChannel.h"

namespace mf::tests
{
/** Vertical Slice 13: EQ, suavização, mudo/solo e reverb do canal Master (DSP puro). */
class MasterChannelTests final : public juce::UnitTest
{
public:
    MasterChannelTests() : juce::UnitTest ("Master Channel Tests", "Engine") {}

    /** RMS (regime permanente) do EQ alimentado por um seno de `frequency` Hz. */
    static double eqRms (double sampleRate, double frequency, float brightness)
    {
        master::MasterEq eq;
        eq.prepare (sampleRate);

        constexpr double twoPi = 6.283185307179586;
        const int warmup = static_cast<int> (sampleRate * 0.2);
        const int measure = static_cast<int> (sampleRate * 0.2);
        double sum = 0.0;

        for (int i = 0; i < warmup + measure; ++i)
        {
            const float in = static_cast<float> (std::sin (twoPi * frequency * i / sampleRate));
            const float out = eq.process (in, brightness);
            if (i >= warmup)
                sum += static_cast<double> (out) * out;
        }

        return std::sqrt (sum / measure);
    }

    void runTest() override
    {
        beginTest ("Neutral brightness (0.5) reconstructs the input exactly, at any frequency");
        {
            master::MasterEq eq;
            eq.prepare (44100.0);
            float maxError = 0.0f;
            for (int i = 0; i < 4000; ++i)
            {
                const float in = 0.6f * std::sin (0.013f * static_cast<float> (i * i % 977)) + 0.2f * ((i % 7) - 3) / 3.0f;
                maxError = std::max (maxError, std::abs (eq.process (in, 0.5f) - in));
            }
            expect (maxError < 1.0e-5f, "neutral EQ must be transparent, error was " + juce::String (maxError));
        }

        beginTest ("Brightness scales only the highs: 10 kHz follows it, 100 Hz barely moves");
        {
            const double dark = eqRms (44100.0, 10000.0, 0.0f);
            const double neutral = eqRms (44100.0, 10000.0, 0.5f);
            const double bright = eqRms (44100.0, 10000.0, 1.0f);
            expect (dark < neutral * 0.7, "darker must cut the highs");
            expect (bright > neutral * 1.3, "brighter must boost the highs");

            const double bassDark = eqRms (44100.0, 100.0, 0.0f);
            const double bassBright = eqRms (44100.0, 100.0, 1.0f);
            expect (std::abs (bassBright / bassDark - 1.0) < 0.1, "bass must not follow the brightness knob");
        }

        beginTest ("Brightness outside 0..1 is clamped (gain stays within 0.5x..1.5x)");
        {
            expectWithinAbsoluteError (master::highGainForBrightness (-3.0f), 0.5f, 1.0e-6f);
            expectWithinAbsoluteError (master::highGainForBrightness (0.0f), 0.5f, 1.0e-6f);
            expectWithinAbsoluteError (master::highGainForBrightness (0.5f), 1.0f, 1.0e-6f);
            expectWithinAbsoluteError (master::highGainForBrightness (1.0f), 1.5f, 1.0e-6f);
            expectWithinAbsoluteError (master::highGainForBrightness (9.0f), 1.5f, 1.0e-6f);
        }

        beginTest ("Filter coefficients stay inside (0,1) for any sample rate, including invalid ones");
        {
            for (const double sr : { -1.0, 0.0, 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
                for (const float hz : { master::kLowCrossoverHz, master::kHighCrossoverHz })
                {
                    const float c = master::onePoleCoefficient (sr, hz);
                    expect (c > 0.0f && c < 1.0f, "coefficient out of range at sr=" + juce::String (sr));
                }

            master::MasterEq eq;
            eq.prepare (0.0);   // taxa inválida não pode gerar NaN
            for (int i = 0; i < 100; ++i)
                expect (std::isfinite (eq.process (0.5f, 0.7f)));
        }

        beginTest ("reset() clears the filter memory; channels are independent");
        {
            master::MasterEq a, b;
            a.prepare (44100.0);
            b.prepare (44100.0);
            for (int i = 0; i < 500; ++i)
                (void) a.process (0.9f, 0.5f);

            a.reset();
            expectWithinAbsoluteError (a.process (0.0f, 0.5f), 0.0f, 1.0e-9f);

            (void) b.process (1.0f, 0.5f);                                  // b já viu sinal...
            master::MasterEq fresh;
            fresh.prepare (44100.0);
            expectWithinAbsoluteError (fresh.process (0.25f, 0.5f), 0.25f, 1.0e-5f);   // ...e um canal novo não é afetado
        }

        beginTest ("Mute/solo rule: Solo overrides Mute (current project decision)");
        {
            expect (! master::isSilenced (false, false));
            expect (master::isSilenced (true, false));
            expect (! master::isSilenced (true, true));
            expect (! master::isSilenced (false, true));
        }

        beginTest ("Master limiter reports clipping before applying its safety limit");
        {
            const auto below = master::limitAndDetect (0.98f);
            expectWithinAbsoluteError (below.value, 0.98f, 1.0e-6f);
            expect (! below.clipped);

            const auto above = master::limitAndDetect (1.4f);
            expectEquals (above.value, 1.0f);
            expect (above.clipped);
        }

        beginTest ("ParamSmoother glides to the target without overshoot and can be snapped");
        {
            master::ParamSmoother s;
            s.snapTo (1.0f);
            expectWithinAbsoluteError (s.value(), 1.0f, 1.0e-9f);

            float previous = s.value();
            bool monotonic = true;
            for (int i = 0; i < 5000; ++i)
            {
                const float v = s.next (0.0f, 0.002f);
                monotonic = monotonic && v <= previous && v >= 0.0f;
                previous = v;
            }
            expect (monotonic, "must decrease monotonically toward the target, never undershoot");
            expect (s.value() < 0.001f, "must have converged after ~5000 samples");
            expect (s.value() > 0.0f);

            // Um degrau no ganho não pode virar um salto de amostra única (é o que causava o estalo).
            master::ParamSmoother g;
            g.snapTo (0.0f);
            expect (g.next (1.0f, 0.002f) < 0.01f);
        }

        beginTest ("Reverb mapping: space 0 is unity dry and no wet; never louder than the limiter budget");
        {
            const auto off = master::reverbForSpace (0.0f);
            expectWithinAbsoluteError (off.dryLevel * 2.0f, 1.0f, 1.0e-6f);   // juce::Reverb dobra o seco
            expectWithinAbsoluteError (off.wetLevel, 0.0f, 1.0e-6f);
            expectWithinAbsoluteError (off.roomSize, 0.25f, 1.0e-6f);

            float lastDry = 1.0f, lastWet = -1.0f, lastRoom = 0.0f;
            for (int i = 0; i <= 20; ++i)
            {
                const auto r = master::reverbForSpace (static_cast<float> (i) / 20.0f);
                expect (r.dryLevel <= lastDry + 1.0e-6f, "dry must not grow with space");
                expect (r.wetLevel >= lastWet - 1.0e-6f, "wet must not shrink with space");
                expect (r.roomSize >= lastRoom - 1.0e-6f, "room must not shrink with space");
                expect (r.roomSize <= 1.0f && r.wetLevel <= 1.0f && r.dryLevel >= 0.0f);
                expect ((r.dryLevel * 2.0f) + (r.wetLevel * 3.0f) <= 1.6f, "combined gain budget at space=" + juce::String (i));
                lastDry = r.dryLevel;
                lastWet = r.wetLevel;
                lastRoom = r.roomSize;
            }

            // Fora de 0..1 é limitado (valor corrompido vindo do arquivo de projeto).
            expectWithinAbsoluteError (master::reverbForSpace (7.0f).wetLevel, master::reverbForSpace (1.0f).wetLevel, 1.0e-6f);
            expectWithinAbsoluteError (master::reverbForSpace (-2.0f).dryLevel, off.dryLevel, 1.0e-6f);
        }
    }
};

static MasterChannelTests masterChannelTests;
} // namespace mf::tests

#include <juce_core/juce_core.h>

#include "Engine/SwingCurve.h"

namespace mf::tests
{
/** Curva e limites do Swing (DSP puro). */
class SwingCurveTests final : public juce::UnitTest
{
public:
    SwingCurveTests() : juce::UnitTest ("Swing Curve Tests", "Engine") {}

    void runTest() override
    {
        beginTest ("Endpoints are unchanged and out-of-range input is clamped");
        {
            expectWithinAbsoluteError (swing::curve (0.0f), 0.0f, 1.0e-7f);
            expectWithinAbsoluteError (swing::curve (1.0f), 1.0f, 1.0e-7f);
            expectWithinAbsoluteError (swing::curve (-3.0f), 0.0f, 1.0e-7f);
            expectWithinAbsoluteError (swing::curve (7.0f), 1.0f, 1.0e-7f);
        }

        beginTest ("Curve is monotonic and never below the linear response");
        {
            float previous = -1.0f;
            for (int i = 0; i <= 100; ++i)
            {
                const float a = static_cast<float> (i) / 100.0f;
                const float c = swing::curve (a);
                expect (c >= previous, "must not decrease at a=" + juce::String (a));
                expect (c >= a - 1.0e-6f, "must respond at least linearly at a=" + juce::String (a));
                previous = c;
            }
        }

        beginTest ("The start of the knob travel is already audible (>= ~10 ms at 120 BPM)");
        {
            // 120 BPM @ 44.1 kHz: 1 passo = 5512.5 amostras (125 ms). 10% do knob precisa passar de 10 ms.
            const double samplesPerStep = 44100.0 * 60.0 / (120.0 * 4.0);
            const int tenPercent = swing::offsetSamples (samplesPerStep, 0.10f);
            const double ms = tenPercent * 1000.0 / 44100.0;
            expect (ms >= 10.0, "10% of the knob gave only " + juce::String (ms) + " ms");

            // ...e o linear antigo ficava abaixo disso (é a razão da curva).
            const double linearMs = samplesPerStep * 0.5 * 0.10 * 1000.0 / 44100.0;
            expect (linearMs < 10.0);
        }

        beginTest ("Offset never exceeds half a step and is zero when off");
        {
            for (const double sps : { 1378.125, 2756.25, 5512.5, 11025.0 })
            {
                expectEquals (swing::offsetSamples (sps, 0.0f), 0);
                expectEquals (swing::offsetSamples (sps, 1.0f), static_cast<int> (std::floor (sps * 0.5)));
                expectEquals (swing::offsetSamples (sps, 9.0f), static_cast<int> (std::floor (sps * 0.5)));
                for (int i = 0; i <= 100; ++i)
                    expect (swing::offsetSamples (sps, static_cast<float> (i) / 100.0f) <= static_cast<int> (sps * 0.5));
            }
        }

        beginTest ("Invalid step lengths give no offset");
        {
            expectEquals (swing::offsetSamples (0.0, 0.5f), 0);
            expectEquals (swing::offsetSamples (-100.0, 0.5f), 0);
        }
    }
};

static SwingCurveTests swingCurveTests;
} // namespace mf::tests

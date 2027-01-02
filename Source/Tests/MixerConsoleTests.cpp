#include <cmath>

#include <juce_core/juce_core.h>

#include "Core/FaderScale.h"
#include "Core/ProjectState.h"
#include "Core/TrackModel.h"

namespace mf::tests
{
/** Console de mixagem: a matemática que liga os controles ao ProjectState (sem GUI). */
class MixerConsoleTests final : public juce::UnitTest
{
public:
    MixerConsoleTests() : juce::UnitTest ("Mixer Console Tests", "Mixer") {}

    void runTest() override
    {
        beginTest ("fromGain is the inverse of toGain across the whole fader travel");
        {
            for (int i = 1; i <= 100; ++i)
            {
                const float position = static_cast<float> (i) / 100.0f;
                const float back = fader::fromGain (fader::toGain (position));
                expect (std::abs (back - position) < 0.001f, "position " + juce::String (position) + " came back as " + juce::String (back));
            }
            expectEquals (fader::fromGain (0.0f), 0.0f);
            expectEquals (fader::fromGain (-1.0f), 0.0f);
            expectEquals (fader::fromGain (1.0f), fader::kUnityPosition);
            expect (std::abs (fader::fromGain (fader::toGain (1.0f)) - 1.0f) < 0.001f);
            expectEquals (fader::fromGain (1000.0f), 1.0f);   // acima de +6 dB trava no fim
        }

        beginTest ("Master fader travel (-inf..0 dB) maps to a gain inside 0..1 and survives the state round trip");
        {
            ProjectState state;
            for (float position : { 0.0f, 0.2f, 0.5f, fader::kUnityPosition })
            {
                state.setMasterGain (fader::toGain (position));
                expect (state.getMasterGain() >= 0.0f && state.getMasterGain() <= 1.0f);
                expect (std::abs (fader::fromGain (state.getMasterGain()) - position) < 0.001f);
            }
            expectEquals (state.getMasterGain(), 1.0f);   // 0 dB = ganho unitário
        }

        beginTest ("Master macros and mute go through the ProjectState and are clamped");
        {
            ProjectState state;
            state.setMasterBrightness (0.8f);
            state.setMasterSpace (0.3f);
            state.setMasterMuted (true);
            expectEquals (state.getMasterBrightness(), 0.8f);
            expectEquals (state.getMasterSpace(), 0.3f);
            expect (state.isMasterMuted());

            state.setMasterBrightness (5.0f);
            state.setMasterSpace (-2.0f);
            expectEquals (state.getMasterBrightness(), 1.0f);
            expectEquals (state.getMasterSpace(), 0.0f);
        }

        beginTest ("Channel-strip controls drive the same TrackModel used by the playlist rows");
        {
            ProjectState state;
            const int id = state.addTrack (TrackType::Drum);
            expect (id >= 0);
            if (auto track = state.getTrackById (id))
            {
                track->setGain (0.5f);
                track->setMuted (true);
                track->setSolo (true);
            }
            if (const auto track = state.getTrackById (id))
            {
                expectEquals (track->getGain(), 0.5f);
                expect (track->isMuted() && track->isSolo());
            }
            expect (state.anyTrackSolo());
        }
    }
};

static MixerConsoleTests mixerConsoleTests;
} // namespace mf::tests

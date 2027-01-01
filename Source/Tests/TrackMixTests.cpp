#include <juce_core/juce_core.h>

#include "Core/ProjectState.h"
#include "Core/TrackMix.h"

namespace mf::tests
{
/** Vertical Slice 14: Mudo / Solo por faixa, no comportamento de uma mesa de mixagem. */
class TrackMixTests final : public juce::UnitTest
{
public:
    TrackMixTests() : juce::UnitTest ("Track Mute/Solo Tests", "Mixer") {}

    void runTest() override
    {
        beginTest ("Audibility truth table (console behaviour)");
        {
            // muted, solo, anySolo -> audível
            expect (mix::isAudible (false, false, false));     // normal
            expect (! mix::isAudible (true, false, false));    // mudo
            expect (! mix::isAudible (false, false, true));    // outra faixa em solo silencia esta
            expect (! mix::isAudible (true, false, true));
            expect (mix::isAudible (false, true, true));       // a faixa em solo soa
            expect (mix::isAudible (true, true, true));        // Solo vence Mudo na mesma faixa
        }

        beginTest ("Effective gain keeps the fader when audible and is exactly 0 otherwise");
        {
            expectEquals (mix::effectiveGainPermille (1000, false, false, false), 1000);
            expectEquals (mix::effectiveGainPermille (1500, true, false, false), 0);
            expectEquals (mix::effectiveGainPermille (1500, false, false, true), 0);
            expectEquals (mix::effectiveGainPermille (1500, false, true, true), 1500);
            expectEquals (mix::effectiveGainPermille (0, false, true, true), 0);
        }

        beginTest ("Several tracks in solo all sound; the rest are silent");
        {
            const bool solo[4]  = { true, false, true, false };
            const bool muted[4] = { false, false, false, true };
            bool anySolo = false;
            for (const bool s : solo)
                anySolo = anySolo || s;

            expect (anySolo);
            expect (mix::isAudible (muted[0], solo[0], anySolo));
            expect (! mix::isAudible (muted[1], solo[1], anySolo));
            expect (mix::isAudible (muted[2], solo[2], anySolo));
            expect (! mix::isAudible (muted[3], solo[3], anySolo));
        }

        beginTest ("Mute and solo are stored on the track, default off, and are one undo step each");
        {
            ProjectState state;
            const int a = state.addTrack (TrackType::Drum);
            const int b = state.addTrack (TrackType::Melody);

            expect (! state.getTrackById (a)->isMuted());
            expect (! state.getTrackById (a)->isSolo());
            expect (! state.anyTrackSolo());

            state.getTrackById (a)->setMuted (true);
            state.getTrackById (b)->setSolo (true);
            expect (state.getTrackById (a)->isMuted());
            expect (! state.getTrackById (b)->isMuted());
            expect (state.getTrackById (b)->isSolo());
            expect (state.anyTrackSolo());

            state.getUndoManager().undo();            // desfaz o Solo de b
            expect (! state.anyTrackSolo());
            expect (state.getTrackById (a)->isMuted());

            state.getUndoManager().undo();            // desfaz o Mudo de a
            expect (! state.getTrackById (a)->isMuted());
            state.getUndoManager().redo();
            expect (state.getTrackById (a)->isMuted());
        }

        beginTest ("Setting the same value again does not dirty the undo history");
        {
            ProjectState state;
            const int a = state.addTrack (TrackType::Drum);
            state.getTrackById (a)->setMuted (true);
            state.getUndoManager().beginNewTransaction();
            state.getTrackById (a)->setMuted (true);   // nada a fazer
            state.getUndoManager().undo();             // desfaz o mudo original, não um passo vazio
            expect (! state.getTrackById (a)->isMuted());
        }

        beginTest ("Mute/solo persist through save and load; old projects load as all-audible");
        {
            ProjectState state;
            const int a = state.addTrack (TrackType::Drum);
            const int b = state.addTrack (TrackType::Harmony);
            state.getTrackById (a)->setMuted (true);
            state.getTrackById (b)->setSolo (true);

            const auto json = state.createJsonString();
            ProjectState loaded;
            expect (loaded.loadFromJsonString (json));
            expect (loaded.getTrackByIndex (0)->isMuted());
            expect (! loaded.getTrackByIndex (0)->isSolo());
            expect (loaded.getTrackByIndex (1)->isSolo());
            expect (loaded.anyTrackSolo());

            ProjectState fresh;                         // sem nenhuma das duas propriedades
            fresh.addTrack (TrackType::Drum);
            const auto cleanJson = fresh.createJsonString();
            expect (! cleanJson.contains ("\"muted\""));
            expect (! cleanJson.contains ("\"solo\""));
            ProjectState reloaded;
            expect (reloaded.loadFromJsonString (cleanJson));
            expect (! reloaded.anyTrackSolo());
            expect (! reloaded.getTrackByIndex (0)->isMuted());
        }

        beginTest ("Removing the soloed track releases everyone else");
        {
            ProjectState state;
            state.addTrack (TrackType::Drum);
            const int b = state.addTrack (TrackType::Melody);
            state.getTrackById (b)->setSolo (true);
            expect (state.anyTrackSolo());
            expect (state.removeTrack (b));
            expect (! state.anyTrackSolo());
        }
    }
};

static TrackMixTests trackMixTests;
} // namespace mf::tests

#include <juce_core/juce_core.h>

#include "Core/ProjectState.h"

namespace mf::tests
{
/** Vertical Slice 12: trim, divisão e movimento de clipes de áudio por passo (1/16 de compasso). */
class ClipStepTrimTests final : public juce::UnitTest
{
public:
    ClipStepTrimTests() : juce::UnitTest ("Clip Step Trim Tests", "Clips") {}

    void runTest() override
    {
        beginTest ("stepsToMs and assignSteps");
        {
            expectEquals (clip::stepsToMs (16, 120), 2000);
            expectEquals (clip::stepsToMs (1, 120), 125);
            expectEquals (clip::stepsToMs (-8, 120), -1000);
            expectEquals (clip::stepsToMs (1, 90), 167);
            expectEquals (clip::stepsToMs (5, 0), 0);

            ClipData c;
            clip::assignSteps (c, 5, 37);   // passos [5,37) cobrem os compassos 0..2
            expectEquals (c.startStep, 5);
            expectEquals (c.lengthSteps, 32);
            expectEquals (c.startBar, 0);
            expectEquals (c.lengthBars, 3);

            clip::assignSteps (c, 32, 64);  // alinhado
            expectEquals (c.startBar, 2);
            expectEquals (c.lengthBars, 2);
        }

        beginTest ("Audio: trim left by steps moves the offset by exact milliseconds; one undo step");
        {
            ProjectState state;
            state.setBpm (120);                                           // 1 passo = 125 ms
            const int voice = state.addTrack (TrackType::Record);
            expect (state.addRecordedTake (voice, "a.wav", 0, 20.0) > 0);  // compassos [0,10)
            const int id = state.getClips (voice)[0].id;

            expect (state.trimClipStartStep (voice, id, 5));
            auto c = state.getClips (voice)[0];
            expectEquals (c.startStep, 5);
            expectEquals (c.endStep(), 160);
            expectEquals (c.startBar, 0);
            expectEquals (c.lengthBars, 10);
            expectEquals (c.offsetMs, 625);

            expect (state.trimClipStartStep (voice, id, 21));
            c = state.getClips (voice)[0];
            expectEquals (c.startBar, 1);
            expectEquals (c.offsetMs, 2625);

            expect (! state.trimClipStartStep (voice, id, 21));   // sem mudança
            expect (state.trimClipStartStep (voice, id, 0));      // volta ao início do áudio
            expectEquals (state.getClips (voice)[0].offsetMs, 0);
            expect (! state.trimClipStartStep (voice, id, -1));

            state.getUndoManager().undo();                        // UM passo
            expectEquals (state.getClips (voice)[0].startStep, 21);
            expectEquals (state.getClips (voice)[0].offsetMs, 2625);
        }

        beginTest ("Audio: trim right by steps, and it can be re-opened again");
        {
            ProjectState state;
            state.setBpm (120);
            const int voice = state.addTrack (TrackType::Record);
            expect (state.addRecordedTake (voice, "a.wav", 0, 8.0) > 0);   // 4 compassos
            const int id = state.getClips (voice)[0].id;

            expect (state.trimClipEndStep (voice, id, 40));
            auto c = state.getClips (voice)[0];
            expectEquals (c.endStep(), 40);
            expectEquals (c.lengthBars, 3);                                 // cobre compassos 0..2
            expectEquals (c.offsetMs, 0);

            expect (state.trimClipEndStep (voice, id, 64));
            expectEquals (state.getClips (voice)[0].lengthBars, 4);

            expect (! state.trimClipEndStep (voice, id, 0));                // fim antes do início
            expect (! state.trimClipEndStep (voice, id, 65 + 256));         // fora da Playlist
            state.getUndoManager().undo();
            expectEquals (state.getClips (voice)[0].endStep(), 40);
        }

        beginTest ("Neighbours can share a bar; occupancy is measured in steps");
        {
            ProjectState state;
            state.setBpm (120);
            const int voice = state.addTrack (TrackType::Record);
            expect (state.addRecordedTake (voice, "a.wav", 0, 8.0) > 0);   // a: [0,4)
            const int a = state.getClips (voice)[0].id;
            expect (state.trimClipEndStep (voice, a, 24));                  // a: passos [0,24)

            expect (state.addRecordedTake (voice, "b.wav", 32, 8.0) > 0);   // b: compassos [2,6)
            const int b = state.getClips (voice).back().id;
            expectEquals (state.getClips (voice).back().startStep, 32);
            expect (state.trimClipStartStep (voice, b, 56));                // b: [56,96), offset 3000 ms
            expect (state.trimClipEndStep (voice, a, 40));                  // a termina no meio do compasso 2

            expect (state.canTrimClipStartStep (voice, b, 40));             // colado em a
            expect (! state.canTrimClipStartStep (voice, b, 39));           // invadiria a
            expect (state.canTrimClipEndStep (voice, a, 56));               // colado em b
            expect (! state.canTrimClipEndStep (voice, a, 57));             // invadiria b
            expect (state.canPlaceClipAtStep (voice, 40, 16));              // cabe entre a e b
            expect (! state.canPlaceClipAtStep (voice, 40, 17));
        }

        beginTest ("Cannot open before the audio start nor skip past its end");
        {
            ProjectState state;
            state.setBpm (120);
            const int voice = state.addTrack (TrackType::Record);
            expect (state.addRecordedTake (voice, "a.wav", 0, 2.0) > 0);   // 1 compasso
            const int id = state.getClips (voice)[0].id;
            expect (state.moveClipToStep (voice, id, 32));                  // [32,48)
            expect (! state.canTrimClipStartStep (voice, id, 31));          // antes do áudio (offset < 0)
            expect (state.canTrimClipStartStep (voice, id, 40));
            expect (! state.canTrimClipStartStep (voice, id, 48));          // zero passos
        }

        beginTest ("Pattern clips accept only bar multiples");
        {
            ProjectState state;
            const int drum = state.addTrack (TrackType::Drum);
            const int id = state.addClip (drum, 2, 4);                      // passos [32,96)
            expect (! state.trimClipStartStep (drum, id, 40));
            expect (! state.trimClipEndStep (drum, id, 90));
            expect (! state.moveClipToStep (drum, id, 33));
            expect (state.splitClipAtStep (drum, id, 40) < 0);
            expect (state.trimClipStartStep (drum, id, 48));                // múltiplo de 16: ok
            expect (state.splitClipAtStep (drum, id, 64) > 0);
            expectEquals ((int) state.getClips (drum).size(), 2);
        }

        beginTest ("splitClipAtStep: second clip continues the audio; shared bar; undo");
        {
            ProjectState state;
            state.setBpm (120);
            const int voice = state.addTrack (TrackType::Record);
            expect (state.addRecordedTake (voice, "a.wav", 0, 8.0) > 0);   // [0,64)
            const int id = state.getClips (voice)[0].id;

            const int newId = state.splitClipAtStep (voice, id, 22);       // meio do compasso 1
            expect (newId > 0);
            const auto clips = state.getClips (voice);
            expectEquals ((int) clips.size(), 2);

            expectEquals (clips[0].id, id);
            expectEquals (clips[0].startStep, 0);
            expectEquals (clips[0].endStep(), 22);
            expectEquals (clips[0].lengthBars, 2);

            expectEquals (clips[1].id, newId);
            expectEquals (clips[1].startStep, 22);
            expectEquals (clips[1].endStep(), 64);
            expectEquals (clips[1].startBar, 1);
            expectEquals (clips[1].offsetMs, 22 * 125);
            expectEquals (clips[1].takeId, clips[0].takeId);

            expect (state.splitClipAtStep (voice, id, 0) < 0);              // fora do clipe
            expect (state.splitClipAtStep (voice, id, 22) < 0);             // no fim do clipe

            state.getUndoManager().undo();
            expectEquals ((int) state.getClips (voice).size(), 1);
            expectEquals (state.getClips (voice)[0].endStep(), 64);
        }

        beginTest ("Bar-based trim/split still work on clips that were fine-trimmed");
        {
            ProjectState state;
            state.setBpm (120);
            const int voice = state.addTrack (TrackType::Record);
            expect (state.addRecordedTake (voice, "a.wav", 0, 8.0) > 0);
            const int id = state.getClips (voice)[0].id;
            expect (state.trimClipStartStep (voice, id, 3));
            expect (state.trimClipEndStep (voice, id, 60));

            const int newId = state.splitClip (voice, id, 2);               // compasso 2 = passo 32
            expect (newId > 0);
            const auto clips = state.getClips (voice);
            expectEquals (clips[0].startStep, 3);
            expectEquals (clips[0].endStep(), 32);
            expectEquals (clips[1].startStep, 32);
            expectEquals (clips[1].endStep(), 60);
            expectEquals (clips[1].offsetMs, 32 * 125);

            expect (state.trimClipStart (voice, newId, 3));                 // bar trim: início = passo 48
            expectEquals (state.getClips (voice)[1].startStep, 48);
            expectEquals (state.getClips (voice)[1].endStep(), 60);
        }

        beginTest ("moveClipToStep keeps the length and the audio excerpt; bar move keeps the cut phase");
        {
            ProjectState state;
            state.setBpm (120);
            const int voice = state.addTrack (TrackType::Record);
            expect (state.addRecordedTake (voice, "a.wav", 0, 4.0) > 0);   // [0,32)
            const int id = state.getClips (voice)[0].id;
            expect (state.trimClipStartStep (voice, id, 4));                // [4,32), offset 500
            expect (state.moveClipToStep (voice, id, 4 + 32));
            const auto c = state.getClips (voice)[0];
            expectEquals (c.startStep, 36);
            expectEquals (c.lengthSteps, 28);
            expectEquals (c.offsetMs, 500);
            expect (! state.moveClipToStep (voice, id, 36));                // sem mudança
            expect (! state.moveClipToStep (voice, id, 250));               // estouraria a Playlist
            state.getUndoManager().undo();
            expectEquals (state.getClips (voice)[0].startStep, 4);
        }

        beginTest ("Persistence: a fine-trimmed audio clip round-trips through save/load");
        {
            ProjectState state;
            state.setBpm (120);
            const int voice = state.addTrack (TrackType::Record);
            expect (state.addRecordedTake (voice, "a.wav", 0, 8.0) > 0);
            const int id = state.getClips (voice)[0].id;
            expect (state.trimClipStartStep (voice, id, 5));
            expect (state.trimClipEndStep (voice, id, 50));

            const auto json = state.createJsonString();
            ProjectState loaded;
            expect (loaded.loadFromJsonString (json));
            const auto c = loaded.getClips (loaded.getTrackByIndex (0)->getId())[0];
            expectEquals (c.startStep, 5);
            expectEquals (c.lengthSteps, 45);
            expectEquals (c.offsetMs, 625);
        }
    }
};

static ClipStepTrimTests clipStepTrimTests;
} // namespace mf::tests

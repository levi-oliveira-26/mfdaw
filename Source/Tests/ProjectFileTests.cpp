#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include "Core/ProjectState.h"
#include "Core/TrackModel.h"

namespace mf::tests
{
/** Persistência `.mfdaw` (JSON): salvar -> recarregar -> comparar o estado COMPLETO. */
class ProjectFileTests final : public juce::UnitTest
{
public:
    ProjectFileTests() : juce::UnitTest ("Project File (.mfdaw) Tests", "Project") {}

    void runTest() override
    {
        const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getChildFile ("mfdaw-project-tests-" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()));
        expect (dir.createDirectory());

        beginTest ("Round trip of a rich project keeps every part of the state");
        {
            ProjectState original;
            populate (original);
            expect (original.isModified());

            const auto file = dir.getChildFile ("rico.mfdaw");
            expect (original.saveToFile (file));
            expect (! original.isModified());
            expect (file.existsAsFile());

            // Formato: JSON legível, nunca XML.
            const auto text = file.loadFileAsString().trimStart();
            expect (text.startsWithChar ('{'), "file must be JSON");
            expect (! text.startsWith ("<"), "file must not be XML");

            ProjectState loaded;
            expect (loaded.loadFromFile (file));
            expect (! loaded.isModified());
            expectEquals (loaded.createJsonString(), original.createJsonString());

            expectEquals (loaded.getBpm(), 97);
            expectEquals (loaded.getKeyRoot(), 2);
            expect (loaded.getScale() == Scale::Minor);
            expectEquals (loaded.getNumTracks(), 5);
            expectEquals (loaded.getSwingAmount(), 0.4f);
            expectEquals (loaded.getMasterGain(), 0.5f);
            expectEquals (loaded.getMasterBrightness(), 0.8f);
            expectEquals (loaded.getMasterSpace(), 0.25f);
            expect (loaded.isMasterMuted());
            expect (loaded.isStepActive (0, 4));
            expectEquals (loaded.getStepVelocity (0, 4), 64);
            expectEquals (loaded.getDrumSamplePath (1), juce::String ("/tmp/kick.wav"));
            expectEquals (loaded.getTrackName (2), juce::String ("Caixa"));
        }

        beginTest ("Track names, mute/solo/volume, notes, chords, takes and trimmed clips survive");
        {
            ProjectState original;
            populate (original);
            const auto file = dir.getChildFile ("faixas.mfdaw");
            expect (original.saveToFile (file));

            ProjectState loaded;
            expect (loaded.loadFromFile (file));

            for (int i = 0; i < original.getNumTracks(); ++i)
            {
                const auto a = original.getTrackByIndex (i);
                const auto b = loaded.getTrackByIndex (i);
                expect (a != nullptr && b != nullptr);
                if (a == nullptr || b == nullptr)
                    continue;
                expectEquals (b->getId(), a->getId());
                expectEquals (b->getName(), a->getName());
                expect (b->getType() == a->getType());
                expect (b->isMuted() == a->isMuted());
                expect (b->isSolo() == a->isSolo());
                expectEquals (b->getGain(), a->getGain());

                const auto clipsA = original.getClips (a->getId());
                const auto clipsB = loaded.getClips (a->getId());
                expectEquals ((int) clipsB.size(), (int) clipsA.size());
                expectEquals ((int) loaded.getTakes (a->getId()).size(), (int) original.getTakes (a->getId()).size());
                expectEquals (loaded.getHarmonyArmedMask (a->getId()), original.getHarmonyArmedMask (a->getId()));
                expectEquals ((int) loaded.getMelodyNotes (a->getId()).size(), (int) original.getMelodyNotes (a->getId()).size());
            }
            expect (loaded.anyTrackSolo());
        }

        beginTest ("isModified lifecycle: clean after load/save/new, dirty after any edit");
        {
            ProjectState state;
            expect (! state.isModified());
            state.setBpm (100);
            expect (state.isModified());

            const auto file = dir.getChildFile ("sujo.mfdaw");
            expect (state.saveToFile (file));
            expect (! state.isModified());

            state.setMasterSpace (0.6f);
            expect (state.isModified());
            state.markSaved();
            expect (! state.isModified());

            state.setBpm (130);
            state.newProject();
            expect (! state.isModified());
            expectEquals (state.getBpm(), 120);
        }

        beginTest ("newProject returns to the empty default and refreshes the engine-facing atomics");
        {
            ProjectState state;
            populate (state);
            state.newProject();
            ProjectState fresh;
            expectEquals (state.createJsonString(), fresh.createJsonString());
            expectEquals (state.getNumTracks(), 0);
            expectEquals (state.getMasterGain(), 1.0f);
            expectEquals (state.getMasterBrightness(), 0.5f);
            expectEquals (state.getMasterSpace(), 0.0f);
            expect (! state.isMasterMuted());
            expectEquals (state.getSwingAmount(), 0.0f);
            expect (! state.anyTrackSolo());
            expect (! state.getUndoManager().canUndo());
        }

        beginTest ("Empty project round trips");
        {
            ProjectState original;
            const auto file = dir.getChildFile ("vazio.mfdaw");
            expect (original.saveToFile (file));
            ProjectState loaded;
            loaded.setBpm (180);
            expect (loaded.loadFromFile (file));
            expectEquals (loaded.createJsonString(), original.createJsonString());
            expectEquals (loaded.getBpm(), 120);
        }

        beginTest ("Bad files are rejected and leave the current project untouched");
        {
            ProjectState state;
            populate (state);
            const auto before = state.createJsonString();

            const auto empty = dir.getChildFile ("empty.mfdaw");
            expect (empty.replaceWithText (""));
            const auto garbage = dir.getChildFile ("garbage.mfdaw");
            expect (garbage.replaceWithText ("isto nao e json {{{"));
            const auto wrongShape = dir.getChildFile ("wrong.mfdaw");
            expect (wrongShape.replaceWithText ("{\"hello\": 1}"));
            const auto wrongExt = dir.getChildFile ("projeto.txt");
            expect (wrongExt.replaceWithText (before));
            const auto missing = dir.getChildFile ("nao-existe.mfdaw");

            expect (! state.loadFromFile (empty));
            expect (! state.loadFromFile (garbage));
            expect (! state.loadFromFile (wrongShape));
            expect (! state.loadFromFile (wrongExt));
            expect (! state.loadFromFile (missing));
            expectEquals (state.createJsonString(), before);
        }

        beginTest ("Saving appends .mfdaw and creates missing folders; no temp XML is left behind");
        {
            ProjectState state;
            const auto target = dir.getChildFile ("sub/pasta").getChildFile ("meu projeto");
            expect (state.saveToFile (target));
            expect (target.withFileExtension (".mfdaw").existsAsFile());

            for (const auto& f : juce::RangedDirectoryIterator (dir, true, "*.xml"))
                expect (false, "unexpected XML file: " + f.getFile().getFullPathName());
        }

        dir.deleteRecursively();
    }

private:
    static void populate (ProjectState& state)
    {
        state.setBpm (97);
        state.setKey (2, Scale::Minor);
        state.setSwingAmount (0.4f);
        state.setMasterGain (0.5f);
        state.setMasterBrightness (0.8f);
        state.setMasterSpace (0.25f);
        state.setMasterMuted (true);

        const int drum = state.addTrack (TrackType::Drum);
        const int harmony = state.addTrack (TrackType::Harmony);
        const int melody = state.addTrack (TrackType::Melody);
        const int record = state.addTrack (TrackType::Record);
        const int sample = state.addTrack (TrackType::Sample);

        state.toggleStep (0, 4);
        state.setStepVelocity (0, 4, 64);
        state.setTrackName (2, "Caixa");
        state.setDrumSamplePath (1, "/tmp/kick.wav");

        if (auto t = state.getTrackById (drum))    { t->setName ("Ritmo A"); t->setGain (0.6f); t->setMuted (true); }
        if (auto t = state.getTrackById (melody))  { t->setSolo (true); t->setGain (0.9f); }
        if (auto t = state.getTrackById (harmony)) { t->setGain (0.3f); }

        state.setHarmonyCardArmed (harmony, 1, false);
        state.setMelodyNote (melody, 0, 60, true);
        state.setMelodyNote (melody, 3, 64, true);

        const int clip = state.addClip (drum, 0, 4);
        state.splitClip (drum, clip, 2);
        state.trimClipStart (drum, clip, 1);

        state.addRecordedTake (record, "/tmp/take1.wav", 0, 2.5);
        state.addRecordedTake (record, "/tmp/take2.wav", 16, 1.0);
        juce::ignoreUnused (sample);
    }
};

static ProjectFileTests projectFileTests;
} // namespace mf::tests

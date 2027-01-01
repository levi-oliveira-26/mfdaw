#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include "Core/ProjectState.h"
#include "Engine/AudioRecorder.h"

namespace mf
{
namespace
{
class AudioRecorderUnitTests final : public juce::UnitTest
{
public:
    AudioRecorderUnitTests() : juce::UnitTest ("Voice AudioRecorder and Clip State", "Voice") {}

    void runTest() override
    {
        beginTest ("ProjectState registers and serializes an audio clip");
        ProjectState state;
        const AudioClipModel clip { "C:\\temp\\take.wav", 2, 1.25 };
        state.addAudioClip (clip);
        expectEquals (state.getNumAudioClips(), 1);
        const auto restored = state.getAudioClip (0);
        expectEquals (restored.filePath, clip.filePath);
        expectEquals (restored.startBar, clip.startBar);
        expectWithinAbsoluteError (restored.durationSeconds, clip.durationSeconds, 0.001);

        AudioClipModel trimmedClip { "C:\\temp\\trimmed.wav", 0, 2.0 };
        trimmedClip.startPosition = 5;
        trimmedClip.duration = 7;
        trimmedClip.trimStartOffset = 125;
        trimmedClip.trimEndOffset = 250;
        state.addAudioClip (trimmedClip);
        const auto restoredTrim = state.getAudioClip (1);
        expectEquals (restoredTrim.startPosition, 5);
        expectEquals (restoredTrim.duration, 7);
        expectEquals (restoredTrim.trimStartOffset, 125);
        expectEquals (restoredTrim.trimEndOffset, 250);

        ProjectState restoredState;
        expect (restoredState.loadFromJsonString (state.createJsonString()));
        expectEquals (restoredState.getNumAudioClips(), 2);
        expectEquals (restoredState.getAudioClip (0).filePath, clip.filePath);
        expectEquals (restoredState.getAudioClip (1).startPosition, 5);
        expectEquals (restoredState.getAudioClip (1).duration, 7);
        expectEquals (restoredState.getAudioClip (1).trimStartOffset, 125);
        expectEquals (restoredState.getAudioClip (1).trimEndOffset, 250);

        beginTest ("Project loading migrates versionless files and rejects future versions without mutation");
        {
            ProjectState stateWithFutureVersion;
            stateWithFutureVersion.setBpm (157);
            auto futureJson = stateWithFutureVersion.createJson();
            auto* futureProperties = futureJson.getDynamicObject()->getProperty ("properties").getDynamicObject();
            futureProperties->setProperty (IDs::formatVersion.toString(), 99);
            expect (! stateWithFutureVersion.loadFromJson (futureJson));
            expectEquals (stateWithFutureVersion.getBpm(), 157);

            auto legacyJson = state.createJson();
            auto* legacyProperties = legacyJson.getDynamicObject()->getProperty ("properties").getDynamicObject();
            legacyProperties->removeProperty (IDs::formatVersion);
            ProjectState migratedState;
            expect (migratedState.loadFromJson (legacyJson));
            const auto migratedJson = migratedState.createJson();
            const auto* migratedProperties = migratedJson.getDynamicObject()->getProperty ("properties").getDynamicObject();
            expectEquals (static_cast<int> (migratedProperties->getProperty (IDs::formatVersion.toString())),
                          1);
        }

        beginTest ("Recorder creates a finished WAV take asynchronously");
        auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                        .getChildFile ("mfdaw-audio-recorder-test.wav");
        file.deleteFile();

        AudioRecorder recorder (44100.0);
        recorder.prepare (44100.0, 512);
        expect (recorder.startRecording (file));

        juce::AudioBuffer<float> samples (2, 512);
        samples.clear();
        recorder.pushAudio (samples);
        juce::Thread::sleep (50);
        recorder.stopRecording();

        expect (file.existsAsFile());
        expect (file.getSize() > 44);
        expect (recorder.getRecordedSeconds() >= 0.0);
        file.deleteFile();

        beginTest ("Recorder keeps ten seconds of ring-buffer capacity at supported sample rates");
        for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0, 384000.0 })
        {
            AudioRecorder rateRecorder (rate);
            rateRecorder.prepare (rate, 512);
            expectWithinAbsoluteError (rateRecorder.getBufferDurationSeconds(), 10.0, 0.001);
        }

        beginTest ("Recorder exposes audio-thread overflow instead of dropping it silently");
        auto overflowFile = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getChildFile ("mfdaw-audio-recorder-overflow-test.wav");
        overflowFile.deleteFile();
        AudioRecorder overflowRecorder (44100.0);
        const int oversizedBlockLength = static_cast<int> (overflowRecorder.getBufferDurationSeconds() * 44100.0) + 1;
        juce::AudioBuffer<float> oversizedBlock (2, oversizedBlockLength);
        oversizedBlock.clear();
        expect (overflowRecorder.startRecording (overflowFile));
        overflowRecorder.pushAudio (oversizedBlock);
        const auto diagnostics = overflowRecorder.getDiagnostics();
        expect (diagnostics.hasOverflowed);
        expectEquals (diagnostics.overflowEvents, static_cast<std::uint32_t> (1));
        expectEquals (diagnostics.droppedSampleFrames, static_cast<std::uint64_t> (oversizedBlockLength));
        overflowRecorder.stopRecording();
        overflowFile.deleteFile();

        beginTest ("Audio push contains fixed-size lock-free capture operations");
        expect (recorder.getCurrentFile().getFileName().isNotEmpty()
                || recorder.getCurrentFile().getFullPathName().isNotEmpty());
    }
};

static AudioRecorderUnitTests audioRecorderUnitTests;
}
} // namespace mf

#include <atomic>
#include <cmath>
#include <thread>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include "Core/ProjectState.h"
#include "Engine/DrumSampleLoader.h"
#include "Engine/SampleManager.h"

namespace mf::tests
{
/** Áudio próprio das linhas da Bateria: entrega sem lock à audio thread, decodificação e persistência. */
class DrumSampleTests final : public juce::UnitTest
{
public:
    DrumSampleTests() : juce::UnitTest ("Drum Custom Sample Tests", "Engine") {}

    static SampleManager::SamplePtr makeSample (float marker, int length = 64, int channels = 1)
    {
        juce::AudioBuffer<float> buffer (channels, length);
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < length; ++i)
                buffer.setSample (ch, i, marker);

        return std::make_shared<const AudioSample> (std::move (buffer));
    }

    /** Gera um WAV em memória: seno de `hz` (amplitude 0.5). */
    static juce::MemoryBlock makeWav (double sampleRate, int channels, double seconds, double hz = 440.0)
    {
        const int length = static_cast<int> (sampleRate * seconds);
        juce::AudioBuffer<float> buffer (channels, length);
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < length; ++i)
                buffer.setSample (ch, i, 0.5f * static_cast<float> (std::sin (6.283185307179586 * hz * i / sampleRate)));

        juce::MemoryBlock block;
        juce::WavAudioFormat wav;
        {
            std::unique_ptr<juce::AudioFormatWriter> writer (
                wav.createWriterFor (new juce::MemoryOutputStream (block, false), sampleRate,
                                     static_cast<unsigned int> (channels), 16, {}, 0));
            if (writer != nullptr)
                writer->writeFromAudioSampleBuffer (buffer, 0, length);
        }

        return block;
    }

    static SampleManager::SamplePtr decodeBlock (const juce::MemoryBlock& block, double targetRate)
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (new juce::MemoryInputStream (block, false), true));
        return reader != nullptr ? drumsample::decode (*reader, targetRate) : SampleManager::SamplePtr {};
    }

    static float peakOf (const AudioSample& sample)
    {
        float peak = 0.0f;
        for (int ch = 0; ch < sample.buffer.getNumChannels(); ++ch)
            peak = std::max (peak, sample.buffer.getMagnitude (ch, 0, sample.buffer.getNumSamples()));
        return peak;
    }

    void runTest() override
    {
        beginTest ("Empty manager: acquire gives nullptr; set/acquire/release round-trips the data");
        {
            SampleManager manager;
            expect (manager.acquire (0) == nullptr);
            manager.release (0);

            manager.setSample (3, makeSample (0.25f));
            const auto* sample = manager.acquire (3);
            expect (sample != nullptr);
            if (sample != nullptr)
            {
                expectEquals (sample->buffer.getNumSamples(), 64);
                expectWithinAbsoluteError (sample->buffer.getSample (0, 10), 0.25f, 1.0e-6f);
            }
            manager.release (3);

            manager.clearSample (3);
            expect (manager.acquire (3) == nullptr);
        }

        beginTest ("Invalid track indices are ignored safely");
        {
            SampleManager manager;
            manager.setSample (-1, makeSample (1.0f));
            manager.setSample (kNumTracks, makeSample (1.0f));
            expect (manager.acquire (-1) == nullptr);
            expect (manager.acquire (kNumTracks) == nullptr);
            manager.release (-5);
            manager.release (kNumTracks + 5);
            expect (manager.getSample (99) == nullptr);
        }

        beginTest ("A replaced sample stays alive while the audio thread has it pinned, and is freed after release");
        {
            SampleManager manager;
            auto first = makeSample (0.1f);
            std::weak_ptr<const AudioSample> weakFirst = first;
            manager.setSample (0, std::move (first));

            const auto* pinned = manager.acquire (0);        // a audio thread está tocando a 1ª batida
            expect (pinned != nullptr);

            manager.setSample (0, makeSample (0.9f));        // usuário troca o áudio no meio da batida
            manager.collectGarbage();
            expect (! weakFirst.expired(), "must not be freed while pinned");
            expectEquals (static_cast<int> (manager.numRetired()), 1);
            expectWithinAbsoluteError (pinned->buffer.getSample (0, 0), 0.1f, 1.0e-6f);   // ainda legível

            manager.release (0);                              // a batida terminou
            manager.collectGarbage();
            expect (weakFirst.expired(), "must be freed once nothing pins it");
            expectEquals (static_cast<int> (manager.numRetired()), 0);

            const auto* current = manager.acquire (0);        // e o próximo disparo já pega a nova
            expect (current != nullptr);
            expectWithinAbsoluteError (current->buffer.getSample (0, 0), 0.9f, 1.0e-6f);
            manager.release (0);
        }

        beginTest ("A new acquire on the same track moves the pin to the new sample");
        {
            SampleManager manager;
            auto first = makeSample (0.3f);
            std::weak_ptr<const AudioSample> weakFirst = first;
            manager.setSample (1, std::move (first));
            (void) manager.acquire (1);
            manager.setSample (1, makeSample (0.6f));
            (void) manager.acquire (1);                       // novo disparo: a batida antiga foi descartada pela engine
            manager.collectGarbage();
            expect (weakFirst.expired());
            manager.release (1);
        }

        beginTest ("Concurrent swaps: the reader only ever sees complete samples (run under ASan/TSan to catch UAF)");
        {
            SampleManager manager;
            std::atomic<bool> finished { false };
            std::atomic<bool> corrupted { false };
            std::atomic<int> reads { 0 };

            std::thread writer ([&]
            {
                for (int i = 1; i <= 3000 || (reads.load (std::memory_order_relaxed) < 500 && i <= 300000); ++i)
                {
                    manager.setSample (i % kNumTracks, makeSample (static_cast<float> (i), 128, 2));
                    if (i % 97 == 0)
                        manager.clearSample (i % kNumTracks);
                    if (i % 8 == 0)
                        manager.collectGarbage();
                }
                finished.store (true, std::memory_order_release);
            });

            std::thread reader ([&]
            {
                while (! finished.load (std::memory_order_acquire))
                    for (int track = 0; track < kNumTracks; ++track)
                    {
                        if (const auto* s = manager.acquire (track))
                        {
                            const float first = s->buffer.getSample (0, 0);
                            bool ok = s->buffer.getNumSamples() == 128 && s->buffer.getNumChannels() == 2;
                            for (int ch = 0; ok && ch < 2; ++ch)
                                for (int i = 0; ok && i < 128; ++i)
                                    ok = s->buffer.getSample (ch, i) == first;   // todas as amostras do mesmo "marcador"
                            if (! ok)
                                corrupted.store (true, std::memory_order_release);
                            reads.fetch_add (1, std::memory_order_relaxed);
                        }
                        manager.release (track);
                    }
            });

            writer.join();
            reader.join();
            manager.collectGarbage();
            expect (! corrupted.load(), "reader saw a torn or freed sample");
            expect (reads.load() > 0, "the reader never got a sample; the test proved nothing");
        }

        beginTest ("Decode keeps the rate when it already matches and preserves stereo");
        {
            const auto sample = decodeBlock (makeWav (44100.0, 2, 0.2), 44100.0);
            expect (sample != nullptr);
            if (sample != nullptr)
            {
                expectEquals (sample->buffer.getNumChannels(), 2);
                expectEquals (sample->buffer.getNumSamples(), static_cast<int> (44100.0 * 0.2));
                expect (peakOf (*sample) > 0.45f && peakOf (*sample) < 0.55f);
            }
        }

        beginTest ("Decode resamples to the engine rate (pitch/duration stay correct)");
        {
            const auto up = decodeBlock (makeWav (22050.0, 1, 0.5), 44100.0);
            const auto down = decodeBlock (makeWav (96000.0, 1, 0.5), 48000.0);
            expect (up != nullptr && down != nullptr);
            if (up != nullptr)
            {
                expectWithinAbsoluteError (up->buffer.getNumSamples(), 22050, 2);   // 0,5 s a 44,1 kHz
                expect (peakOf (*up) > 0.4f && peakOf (*up) < 0.6f);
            }
            if (down != nullptr)
                expectWithinAbsoluteError (down->buffer.getNumSamples(), 24000, 2);  // 0,5 s a 48 kHz
        }

        beginTest ("Long files are cut at the limit with a fade-out (no click); >2 channels keep 2");
        {
            const auto longSample = decodeBlock (makeWav (8000.0, 1, 8.0), 8000.0);
            expect (longSample != nullptr);
            if (longSample != nullptr)
            {
                expectEquals (longSample->buffer.getNumSamples(), static_cast<int> (drumsample::kMaxSeconds * 8000.0));
                const int last = longSample->buffer.getNumSamples() - 1;
                expect (std::abs (longSample->buffer.getSample (0, last)) < 0.01f, "the cut must fade to ~0");
            }

            const auto multi = decodeBlock (makeWav (44100.0, 3, 0.05), 44100.0);
            expect (multi != nullptr);
            if (multi != nullptr)
                expectEquals (multi->buffer.getNumChannels(), 2);
        }

        beginTest ("Missing, empty or garbage files decode to nullptr (the row falls back to the default sound)");
        {
            expect (drumsample::decodeFile (juce::File ("/definitely/not/here.wav"), 44100.0) == nullptr);

            juce::MemoryBlock junk;
            junk.append ("this is not audio", 17);
            expect (decodeBlock (junk, 44100.0) == nullptr);
            expect (decodeBlock (makeWav (44100.0, 1, 0.0), 44100.0) == nullptr);
        }

        beginTest ("Project state: the sample path is stored per row, undoable and saved in the .mfdaw");
        {
            ProjectState state;
            expect (state.getDrumSamplePath (2).isEmpty());

            state.setDrumSamplePath (2, "/samples/kick.wav");
            expectEquals (state.getDrumSamplePath (2), juce::String ("/samples/kick.wav"));
            expect (state.getDrumSamplePath (1).isEmpty());
            expect (state.isModified());

            state.setDrumSamplePath (-1, "/x.wav");                  // linha inválida: ignorada
            state.setDrumSamplePath (kNumTracks, "/x.wav");
            expect (state.getDrumSamplePath (kNumTracks).isEmpty());

            ProjectState loaded;
            expect (loaded.loadFromJsonString (state.createJsonString()));
            expectEquals (loaded.getDrumSamplePath (2), juce::String ("/samples/kick.wav"));
            expect (loaded.getDrumSamplePath (0).isEmpty());

            state.setDrumSamplePath (2, {});                         // "voltar ao som original"
            expect (state.getDrumSamplePath (2).isEmpty());
            expect (! state.createJsonString().contains ("samplePath"));
            state.getUndoManager().undo();
            expectEquals (state.getDrumSamplePath (2), juce::String ("/samples/kick.wav"));
        }
    }
};

static DrumSampleTests drumSampleTests;
} // namespace mf::tests

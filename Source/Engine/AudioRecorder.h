#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

namespace mf
{
class AudioRecorder final : private juce::Thread
{
public:
    struct Diagnostics
    {
        std::uint64_t droppedSampleFrames { 0 };
        std::uint32_t overflowEvents { 0 };
        bool hasOverflowed { false };
        bool writeFailed { false };
        bool reconfiguredWhileRecording { false };
    };

    explicit AudioRecorder (double sampleRate = 44100.0);
    ~AudioRecorder() override;

    void prepare (double newSampleRate, int maximumBlockSize) noexcept;
    bool startRecording (juce::File destination);
    void stopRecording();

    /** Seguro para Audio Thread: não aloca nem bloqueia. */
    void pushAudio (const juce::AudioBuffer<float>& buffer) noexcept;
    void pushAudio (const float* const* channelData, int numChannels, int numSamples) noexcept;

    [[nodiscard]] bool isRecording() const noexcept { return recording.load (std::memory_order_acquire); }
    [[nodiscard]] juce::File getCurrentFile() const noexcept { return currentFile; }
    [[nodiscard]] float getInputLevel() const noexcept { return inputLevel.load (std::memory_order_relaxed); }
    [[nodiscard]] double getRecordedSeconds() const noexcept { return recordedSeconds.load (std::memory_order_relaxed); }
    [[nodiscard]] Diagnostics getDiagnostics() const noexcept;
    [[nodiscard]] double getBufferDurationSeconds() const noexcept
    {
        return sampleRate > 0.0 ? static_cast<double> (ringCapacity) / sampleRate : 0.0;
    }

private:
    void run() override;
    void writePendingAudio() noexcept;
    [[nodiscard]] static int capacityForSampleRate (double rate) noexcept;
    void recordOverflow (int droppedFrames) noexcept;

    static constexpr int numChannels = 2;
    static constexpr double kBufferDurationSeconds = 10.0;
    static constexpr double kMaxBufferedSampleRate = 384000.0;

    int ringCapacity { 0 };
    juce::WaitableEvent ioWakeup;
    juce::WaitableEvent stopped;
    std::unique_ptr<juce::AbstractFifo> fifo;
    juce::AudioBuffer<float> ringBuffer;
    juce::AudioBuffer<float> writeBuffer { numChannels, 4096 };
    juce::AudioFormatManager formatManager;
    std::unique_ptr<juce::AudioFormatWriter> writer;

    double sampleRate { 44100.0 };
    std::atomic<bool> recording { false };
    std::atomic<bool> stopRequested { false };
    juce::File currentFile;
    std::atomic<float> inputLevel { 0.0f };
    std::atomic<double> recordedSeconds { 0.0 };
    std::atomic<std::uint64_t> droppedSampleFrames { 0 };
    std::atomic<std::uint32_t> overflowEvents { 0 };
    std::atomic<bool> hasOverflowed { false };
    std::atomic<bool> writeFailed { false };
    std::atomic<bool> reconfiguredWhileRecording { false };
    std::uint64_t writtenSamples { 0 };
};
} // namespace mf

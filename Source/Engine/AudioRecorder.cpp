#include "Engine/AudioRecorder.h"

#include <cmath>

namespace mf
{
AudioRecorder::AudioRecorder (double initialSampleRate)
    : juce::Thread ("MFDaw Audio Recorder I/O"),
      ringCapacity (capacityForSampleRate (initialSampleRate)),
      fifo (std::make_unique<juce::AbstractFifo> (ringCapacity)),
      ringBuffer (numChannels, ringCapacity),
      sampleRate (initialSampleRate > 0.0 ? initialSampleRate : 44100.0)
{
}

AudioRecorder::~AudioRecorder()
{
    stopRecording();
    stopThread (2000);
}

void AudioRecorder::prepare (double newSampleRate, int maximumBlockSize) noexcept
{
    juce::ignoreUnused (maximumBlockSize);

    if (newSampleRate <= 0.0)
        return;

    if (recording.load (std::memory_order_acquire))
    {
        if (newSampleRate != sampleRate)
            reconfiguredWhileRecording.store (true, std::memory_order_release);
        return;
    }

    if (isThreadRunning())
        stopThread (5000);

    sampleRate = newSampleRate;
    const int wantedCapacity = capacityForSampleRate (newSampleRate);
    if (wantedCapacity != ringCapacity)
    {
        ringCapacity = wantedCapacity;
        ringBuffer.setSize (numChannels, ringCapacity, false, false, true);
        fifo = std::make_unique<juce::AbstractFifo> (ringCapacity);
    }
}

bool AudioRecorder::startRecording (juce::File destination)
{
    if (recording.load (std::memory_order_acquire))
        return false;

    destination.getParentDirectory().createDirectory();
    destination.deleteFile();

    formatManager.registerBasicFormats();
    auto* wavFormat = formatManager.findFormatForFileExtension ("wav");
    if (wavFormat == nullptr)
        return false;

    std::unique_ptr<juce::FileOutputStream> outputStream (destination.createOutputStream());
    if (outputStream == nullptr)
        return false;

    writer.reset (wavFormat->createWriterFor (outputStream.get(),
                                              sampleRate,
                                              numChannels,
                                              24,
                                              juce::StringPairArray(),
                                              0));
    if (writer == nullptr)
        return false;

    juce::ignoreUnused (outputStream.release());

    currentFile = destination;
    writtenSamples = 0;
    recordedSeconds.store (0.0, std::memory_order_release);
    droppedSampleFrames.store (0, std::memory_order_relaxed);
    overflowEvents.store (0, std::memory_order_relaxed);
    hasOverflowed.store (false, std::memory_order_relaxed);
    writeFailed.store (false, std::memory_order_relaxed);
    reconfiguredWhileRecording.store (false, std::memory_order_relaxed);
    stopRequested.store (false, std::memory_order_release);
    fifo->reset();
    recording.store (true, std::memory_order_release);

    if (! isThreadRunning())
        startThread (juce::Thread::Priority::normal);
    ioWakeup.signal();
    return true;
}

void AudioRecorder::stopRecording()
{
    if (! recording.exchange (false, std::memory_order_acq_rel))
    {
        if (isThreadRunning())
            stopThread (5000);
        return;
    }

    stopped.reset();
    stopRequested.store (true, std::memory_order_release);
    ioWakeup.signal();
    stopped.wait (5000);
    stopThread (5000);
}

void AudioRecorder::pushAudio (const juce::AudioBuffer<float>& buffer) noexcept
{
    pushAudio (buffer.getArrayOfReadPointers(), buffer.getNumChannels(), buffer.getNumSamples());
}

void AudioRecorder::pushAudio (const float* const* channelData, int numChannelsIn, int numSamples) noexcept
{
    if (! recording.load (std::memory_order_acquire) || numSamples <= 0)
        return;

    const int channels = juce::jlimit (1, numChannels, numChannelsIn);
    float peak = 0.0f;
    for (int channel = 0; channel < channels; ++channel)
        for (int sample = 0; sample < numSamples; ++sample)
            peak = juce::jmax (peak, std::abs (channelData[channel][sample]));
    inputLevel.store (peak, std::memory_order_relaxed);

    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    fifo->prepareToWrite (numSamples, start1, size1, start2, size2);
    const int writable = size1 + size2;

    if (writable < numSamples)
    {
        recordOverflow (numSamples);
        return;
    }

    const int stored = numSamples;

    for (int channel = 0; channel < channels; ++channel)
        ringBuffer.copyFrom (channel, start1, channelData[channel], size1);

    if (channels == 1)
        ringBuffer.copyFrom (1, start1, channelData[0], size1);

    if (size2 > 0)
    {
        for (int channel = 0; channel < channels; ++channel)
            ringBuffer.copyFrom (channel, start2, channelData[channel] + size1, size2);

        if (channels == 1)
            ringBuffer.copyFrom (1, start2, channelData[0] + size1, size2);
    }

    if (channels < numChannels)
    {
        ringBuffer.clear (channels, start1, size1);
        if (size2 > 0)
            ringBuffer.clear (channels, start2, size2);
    }

    fifo->finishedWrite (stored);
}

AudioRecorder::Diagnostics AudioRecorder::getDiagnostics() const noexcept
{
    return { droppedSampleFrames.load (std::memory_order_relaxed),
             overflowEvents.load (std::memory_order_relaxed),
             hasOverflowed.load (std::memory_order_relaxed),
             writeFailed.load (std::memory_order_relaxed),
             reconfiguredWhileRecording.load (std::memory_order_relaxed) };
}

int AudioRecorder::capacityForSampleRate (double rate) noexcept
{
    const double boundedRate = juce::jlimit (1.0, kMaxBufferedSampleRate, rate > 0.0 ? rate : 44100.0);
    return static_cast<int> (std::ceil (boundedRate * kBufferDurationSeconds));
}

void AudioRecorder::recordOverflow (int droppedFrames) noexcept
{
    droppedSampleFrames.fetch_add (static_cast<std::uint64_t> (juce::jmax (0, droppedFrames)),
                                   std::memory_order_relaxed);
    overflowEvents.fetch_add (1, std::memory_order_relaxed);
    hasOverflowed.store (true, std::memory_order_release);
}

void AudioRecorder::run()
{
    while (! threadShouldExit())
    {
        writePendingAudio();

        if (stopRequested.load (std::memory_order_acquire)
            && fifo->getNumReady() == 0)
        {
            writer.reset();
            stopRequested.store (false, std::memory_order_release);
            stopped.signal();
        }

        ioWakeup.wait (10);
    }
}

void AudioRecorder::writePendingAudio() noexcept
{
    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    fifo->prepareToRead (writeBuffer.getNumSamples(), start1, size1, start2, size2);

    const int readable = size1 + size2;
    if (readable <= 0 || writer == nullptr)
        return;

    for (int channel = 0; channel < numChannels; ++channel)
        writeBuffer.copyFrom (channel, 0, ringBuffer, channel, start1, size1);

    if (size2 > 0)
    {
        for (int channel = 0; channel < numChannels; ++channel)
            writeBuffer.copyFrom (channel, size1, ringBuffer, channel, start2, size2);
    }

    // Depois da primeira falha de I/O, descarte os blocos seguintes sem tentar
    // continuar escrevendo um WAV potencialmente corrompido. A fila ainda precisa
    // ser drenada para que stopRecording() consiga concluir e fechar o writer.
    const bool alreadyFailed = writeFailed.load (std::memory_order_acquire);
    const bool writeSucceeded = ! alreadyFailed
                             && writer->writeFromAudioSampleBuffer (writeBuffer, 0, readable);

    if (! writeSucceeded && ! alreadyFailed)
        writeFailed.store (true, std::memory_order_release);

    fifo->finishedRead (readable);

    // Só contabiliza frames confirmados pelo writer. Em caso de falha, a duração
    // representa o prefixo efetivamente gravado, enquanto Diagnostics sinaliza
    // explicitamente que o take está incompleto.
    if (writeSucceeded)
    {
        writtenSamples += static_cast<std::uint64_t> (readable);
        recordedSeconds.store (static_cast<double> (writtenSamples)
                                   / juce::jmax (1.0, sampleRate),
                               std::memory_order_relaxed);
    }
}
} // namespace mf

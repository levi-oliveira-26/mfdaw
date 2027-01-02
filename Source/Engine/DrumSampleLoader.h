#pragma once

#include <algorithm>
#include <cmath>
#include <memory>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include "Engine/SampleManager.h"

namespace mf::drumsample
{
/** Uma batida de bateria é curta: acima disso o arquivo é cortado (com fade) para não pesar na memória. */
inline constexpr double kMaxSeconds = 5.0;
inline constexpr int kFadeOutSamples = 256;

/**
 * Decodifica um áudio para uso como uma linha da Bateria (MESSAGE THREAD ou thread de fundo; faz I/O
 * e aloca, por isso NUNCA roda na audio thread). Converte para `targetRate` (a engine toca sem
 * reamostrar), limita a 2 canais e a kMaxSeconds, e devolve nullptr se o arquivo for vazio/ilegível.
 */
[[nodiscard]] inline SampleManager::SamplePtr decode (juce::AudioFormatReader& reader, double targetRate)
{
    if (reader.lengthInSamples <= 0 || reader.numChannels == 0 || reader.sampleRate <= 0.0 || targetRate <= 0.0)
        return {};

    const int channels = static_cast<int> (std::min<unsigned int> (reader.numChannels, 2u));
    const auto sourceLimit = static_cast<juce::int64> (std::ceil (kMaxSeconds * reader.sampleRate));
    const int sourceLength = static_cast<int> (std::min<juce::int64> (reader.lengthInSamples, sourceLimit));

    juce::AudioBuffer<float> source (channels, sourceLength);
    source.clear();
    if (! reader.read (&source, 0, sourceLength, 0, true, channels > 1))
        return {};

    juce::AudioBuffer<float> result;
    if (std::abs (reader.sampleRate - targetRate) < 0.5)
    {
        result = std::move (source);
    }
    else
    {
        const double ratio = reader.sampleRate / targetRate;
        const int outLength = std::max (1, static_cast<int> (std::floor (static_cast<double> (sourceLength) / ratio)));
        result.setSize (channels, outLength);
        result.clear();

        for (int ch = 0; ch < channels; ++ch)
        {
            juce::LagrangeInterpolator interpolator;
            interpolator.process (ratio, source.getReadPointer (ch), result.getWritePointer (ch), outLength);
        }
    }

    // Corte seco dá "clique": se o arquivo foi cortado, fecha com um fade curtinho.
    if (reader.lengthInSamples > sourceLength)
    {
        const int fade = std::min (kFadeOutSamples, result.getNumSamples());
        result.applyGainRamp (result.getNumSamples() - fade, fade, 1.0f, 0.0f);
    }

    return std::make_shared<const AudioSample> (std::move (result));
}

/** Atalho: abre um arquivo do disco pelos formatos básicos do JUCE (wav, aiff, flac, ogg...). */
[[nodiscard]] inline SampleManager::SamplePtr decodeFile (const juce::File& file, double targetRate)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    return reader != nullptr ? decode (*reader, targetRate) : SampleManager::SamplePtr {};
}
} // namespace mf::drumsample

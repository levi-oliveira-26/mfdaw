#include "UI/TrackRowComponent.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <tuple>
#include <unordered_map>

#include <juce_audio_formats/juce_audio_formats.h>

#include "Core/FaderScale.h"
#include "Core/TrackMix.h"
#include "UI/TrackPresentation.h"
#include "UI/Theme.h"

namespace mf
{
namespace
{
using WaveformPeaks = std::array<float, 32>;

struct CachedWaveform
{
    WaveformPeaks peaks {};
    bool valid { false };
};

[[nodiscard]] juce::ThreadPool& waveformWorkers()
{
    static juce::ThreadPool workers (2);
    return workers;
}

[[nodiscard]] std::mutex& waveformCacheMutex()
{
    static std::mutex mutex;
    return mutex;
}

[[nodiscard]] std::unordered_map<std::string, CachedWaveform>& waveformCache()
{
    static std::unordered_map<std::string, CachedWaveform> cache;
    return cache;
}

[[nodiscard]] juce::String waveformCacheKey (const juce::File& file, std::int64_t editSignature)
{
    return file.getFullPathName() + "|" + juce::String (file.getSize()) + "|"
           + juce::String (file.getLastModificationTime().toMilliseconds()) + "|"
           + juce::String (editSignature);
}

[[nodiscard]] CachedWaveform readWaveform (const juce::File& file)
{
    CachedWaveform result;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));

    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->numChannels <= 0)
        return result;

    const auto totalSamples = reader->lengthInSamples;
    const int windowSize = static_cast<int> (std::min<std::int64_t> (
        2048, std::max<std::int64_t> (1, totalSamples / static_cast<std::int64_t> (result.peaks.size()))));
    juce::AudioBuffer<float> window (1, windowSize);

    for (std::size_t bin = 0; bin < result.peaks.size(); ++bin)
    {
        const auto latestStart = std::max<std::int64_t> (0, totalSamples - windowSize);
        const auto startSample = result.peaks.size() > 1
                                     ? latestStart * static_cast<std::int64_t> (bin)
                                           / static_cast<std::int64_t> (result.peaks.size() - 1)
                                     : 0;
        window.clear();
        if (reader->read (&window, 0, windowSize, startSample, true, false))
        {
            float peak = 0.0f;
            for (int sample = 0; sample < windowSize; ++sample)
                peak = juce::jmax (peak, std::abs (window.getSample (0, sample)));
            result.peaks[bin] = juce::jlimit (0.0f, 1.0f, peak);
        }
    }

    result.valid = true;
    return result;
}
}

TrackRowComponent::TrackRowComponent (ProjectState& stateToUse, const TrackModel& model)
    : state (stateToUse),
      trackId (model.getId()),
      type (model.getType()),
      action (model.getPrimaryAction())
{
    const auto accent = presentation::colourFor (type);

    // ----- Nome editável (duplo clique) -----
    nameLabel.setEditable (false, true, false);
    nameLabel.setJustificationType (juce::Justification::centredLeft);
    nameLabel.setFont (theme::makeFont (18.0f, true));
    nameLabel.setColour (juce::Label::textColourId, theme::col (theme::kTextPrimary));
    nameLabel.onTextChange = [this]
    {
        if (auto track = state.getTrackById (trackId))
            track->setName (nameLabel.getText());   // vazio é ignorado pelo modelo

        refreshFromState();                          // restaura o texto se foi rejeitado
    };
    addAndMakeVisible (nameLabel);

    // ----- Fader de volume pré-mix (gain staging) -----
    fader.setSliderStyle (juce::Slider::LinearHorizontal);
    fader.setRange (0.0, 1.0, 0.0);
    fader.setTextBoxStyle (juce::Slider::TextBoxRight, false, 80, 24);
    fader.setTextBoxIsEditable (false);
    fader.setDoubleClickReturnValue (true, static_cast<double> (fader::kDefaultPosition));
    fader.setColour (juce::Slider::trackColourId, accent);
    fader.setColour (juce::Slider::backgroundColourId, theme::col (theme::kBorderSubtle));
    fader.setColour (juce::Slider::thumbColourId, theme::col (theme::kTextPrimary));
    fader.textFromValueFunction = [] (double position)
    {
        const float db = fader::toDecibels (static_cast<float> (position));
        return std::isinf (db) ? juce::String ("-inf dB") : juce::String (db, 1) + " dB";
    };
    fader.onValueChange = [this]
    {
        if (auto track = state.getTrackById (trackId))
            track->setGain (static_cast<float> (fader.getValue()));
    };
    addAndMakeVisible (fader);

    // ----- Botão de ação (o que fazer com esta faixa) -----
    actionButton.setButtonText (presentation::actionLabel (action));
    actionButton.setColour (juce::TextButton::buttonColourId, accent.withAlpha (0.85f));
    actionButton.setColour (juce::TextButton::textColourOffId, theme::col (theme::kBgDeep));
    actionButton.onClick = [this]
    {
        if (onTrackSelected)
            onTrackSelected (type);
        if (onAction)
            onAction (action, trackId);
    };
    addAndMakeVisible (actionButton);

    // ----- Mudo / Solo (como numa mesa de mixagem) -----
    const auto styleToggle = [] (juce::TextButton& button, const juce::String& text, juce::uint32 onColour, juce::uint32 onText)
    {
        button.setButtonText (text);
        button.setClickingTogglesState (false);   // o estado vem do ProjectState (refreshFromState)
        button.setColour (juce::TextButton::buttonColourId, theme::col (theme::kBgDeep));
        button.setColour (juce::TextButton::buttonOnColourId, theme::col (onColour));
        button.setColour (juce::TextButton::textColourOffId, theme::col (theme::kTextMuted));
        button.setColour (juce::TextButton::textColourOnId, theme::col (onText));
    };
    styleToggle (muteButton, theme::txt ("M"), theme::kStateMute, theme::kTextPrimary);
    styleToggle (soloButton, theme::txt ("S"), theme::kTextPrimary, theme::kBgDeep);
    muteButton.setTooltip (theme::txt ("Mudo: silencia esta faixa"));
    soloButton.setTooltip (theme::txt ("Solo: toca só as faixas em solo"));
    muteButton.onClick = [this]
    {
        if (auto track = state.getTrackById (trackId))
            track->setMuted (! track->isMuted());
    };
    soloButton.onClick = [this]
    {
        if (auto track = state.getTrackById (trackId))
            track->setSolo (! track->isSolo());
    };
    addAndMakeVisible (muteButton);
    addAndMakeVisible (soloButton);

    // ----- Remover faixa -----
    removeButton.setButtonText (theme::txt ("×"));
    removeButton.onClick = [this] { state.removeTrack (trackId); };   // a Playlist reconstrói de forma assíncrona
    addAndMakeVisible (removeButton);

    refreshFromState();
}

void TrackRowComponent::refreshFromState()
{
    const auto track = state.getTrackById (trackId);
    if (track == nullptr)
        return;

    const auto name = track->getName();
    if (nameLabel.getText() != name)
        nameLabel.setText (name, juce::dontSendNotification);

    muteButton.setToggleState (track->isMuted(), juce::dontSendNotification);
    soloButton.setToggleState (track->isSolo(), juce::dontSendNotification);
    silenced = ! mix::isAudible (track->isMuted(), track->isSolo(), state.anyTrackSolo());

    const double gain = static_cast<double> (track->getGain());
    if (fader.getValue() != gain)
        fader.setValue (gain, juce::dontSendNotification);

    // Não recarrega no meio de um arrasto: a pré-visualização manda até o mouseUp.
    if (dragMode == DragMode::None)
    {
        clips = state.getClips (trackId);
        takes = hasAudioClips() ? state.getTakes (trackId) : std::vector<TakeData> {};
        refreshTakeVisuals();
    }

    repaint();
}

void TrackRowComponent::setSelectedClipId (int clipId)
{
    if (selectedClipId == clipId)
        return;

    selectedClipId = clipId;
    repaint();
}

void TrackRowComponent::setMeterLevel (float level)
{
    meterLevel = juce::jmax (juce::jlimit (0.0f, 1.5f, level), meterLevel * 0.82f);
    repaint (meterArea);
}

const TrackRowComponent::TakeVisual* TrackRowComponent::findTakeVisual (int takeId) const noexcept
{
    for (const auto& visual : takeVisuals)
        if (visual.id == takeId)
            return &visual;

    return nullptr;
}

void TrackRowComponent::refreshTakeVisuals()
{
    if (! hasAudioClips())
    {
        takeVisuals.clear();
        return;
    }

    std::vector<TakeVisual> requiredVisuals;
    for (const auto& clip : clips)
    {
        if (clip.takeId < 0
            || std::any_of (requiredVisuals.begin(), requiredVisuals.end(),
                            [&clip] (const TakeVisual& visual) { return visual.id == clip.takeId; }))
            continue;

        auto takeIt = std::find_if (takes.begin(), takes.end(),
                                    [&clip] (const TakeData& takeData) { return takeData.id == clip.takeId; });
        if (takeIt == takes.end())
            continue;

        TakeVisual visual;
        visual.id = takeIt->id;
        visual.filePath = takeIt->filePath;
        const juce::File file (takeIt->filePath);
        visual.cacheKey = waveformCacheKey (file, takeIt->edit.signature());
        visual.label = (type == TrackType::Sample ? "Amostra " : "Take ") + juce::String (static_cast<int> (std::distance (takes.begin(), takeIt)) + 1);
        requiredVisuals.push_back (std::move (visual));
    }

    for (auto& visual : requiredVisuals)
    {
        const auto* existing = findTakeVisual (visual.id);
        if (existing != nullptr && existing->cacheKey == visual.cacheKey)
        {
            visual = *existing;
            continue;
        }

        const auto cacheKey = visual.cacheKey;
        CachedWaveform cached;
        bool cacheHit = false;
        {
            std::lock_guard<std::mutex> lock (waveformCacheMutex());
            const auto it = waveformCache().find (cacheKey.toStdString());
            if (it != waveformCache().end())
            {
                cached = it->second;
                cacheHit = true;
            }
        }

        if (cacheHit)
        {
            visual.peaks = cached.peaks;
            visual.state = cached.valid ? TakeVisual::State::Ready : TakeVisual::State::Missing;
        }
        else
        {
            const auto safeThis = juce::Component::SafePointer<TrackRowComponent> (this);
            const int takeId = visual.id;
            const juce::File file (visual.filePath);
            waveformWorkers().addJob ([safeThis, takeId, cacheKey, file]
            {
                auto result = readWaveform (file);
                {
                    std::lock_guard<std::mutex> lock (waveformCacheMutex());
                    auto& cache = waveformCache();
                    if (cache.size() >= 512)
                        cache.erase (cache.begin());
                    cache[cacheKey.toStdString()] = result;
                }

                juce::MessageManager::callAsync ([safeThis, takeId, cacheKey, result]
                {
                    if (safeThis != nullptr)
                        safeThis->waveformReady (takeId, cacheKey, result.peaks, result.valid);
                });
            });
        }
    }

    takeVisuals = std::move (requiredVisuals);
}

void TrackRowComponent::waveformReady (int takeId, const juce::String& cacheKey,
                                       const std::array<float, 32>& peaks, bool valid)
{
    for (auto& visual : takeVisuals)
        if (visual.id == takeId && visual.cacheKey == cacheKey)
        {
            visual.peaks = peaks;
            visual.state = valid ? TakeVisual::State::Ready : TakeVisual::State::Missing;
            repaint();
            return;
        }
}

void TrackRowComponent::paint (juce::Graphics& g)
{
    using namespace theme;

    const auto bounds = getLocalBounds();
    const auto accent = presentation::colourFor (type);
    const auto header = bounds.withWidth (kHeaderWidth);

    // Cabeçalho
    g.setColour (col (kSurfaceElevated));
    g.fillRect (header);
    g.setColour (accent);
    g.fillRect (header.withWidth (kGrid));

    // Lane: grade de compassos (largura proporcional) + clipes.
    g.setColour (col (kBgDeep));
    g.fillRect (bounds.withTrimmedLeft (kHeaderWidth));

    const float bw = barWidth();
    const float beatWidth = bw / 4.0f;
    for (int bar = 0; bar < kPlaylistBars; ++bar)
    {
        for (int beat = 1; beat <= 4; ++beat)
        {
            if (bar == kPlaylistBars - 1 && beat == 4)
                continue;

            const int x = kHeaderWidth + juce::roundToInt (bar * bw + beat * beatWidth);
            g.setColour (col (kBorderSubtle).withAlpha (beat == 4 ? 0.9f : 0.42f));
            g.drawVerticalLine (x, 0.0f, static_cast<float> (bounds.getHeight()));
        }
    }

    g.setFont (makeFont (13.0f, true));
    for (const auto& c : clips)
    {
        const bool isDragged = dragMode != DragMode::None && c.id == dragOriginal.id;
        const auto rect = clipBounds (isDragged ? dragPreview : c);

        g.setColour (accent.withAlpha (silenced ? 0.3f : (isDragged ? 1.0f : 0.85f)));   // esmaecido = não soa
        g.fillRect (rect);

        if (hasAudioClips())
        {
            const auto* visual = findTakeVisual (c.takeId);
            auto labelArea = rect.reduced (6.0f, 4.0f);
            labelArea = labelArea.removeFromTop (18.0f);
            g.setColour (col (kBgDeep));
            const auto takeLabel = visual == nullptr ? theme::txt ("Sem áudio")
                                   : visual->state == TakeVisual::State::Loading ? theme::txt ("Carregando áudio…")
                                   : visual->state == TakeVisual::State::Missing ? theme::txt ("Áudio indisponível")
                                                                                 : visual->label;
            g.drawText (takeLabel,
                        labelArea, juce::Justification::centredLeft, true);

            if (visual != nullptr && visual->state == TakeVisual::State::Ready)
            {
                auto waveArea = rect.reduced (5.0f, 4.0f).withTrimmedTop (24.0f).withTrimmedBottom (5.0f);
                const float centreY = waveArea.getCentreY();
                const float halfHeight = juce::jmax (1.0f, waveArea.getHeight() * 0.48f);
                const auto takeIt = std::find_if (takes.begin(), takes.end(),
                                                  [&c] (const TakeData& t) { return t.id == c.takeId; });
                std::size_t firstBin = 0;
                std::size_t endBin = visual->peaks.size();
                float visibleWidthRatio = 1.0f;
                if (takeIt != takes.end() && takeIt->durationSeconds > 0.0)
                {
                    const double sourceDuration = takeIt->durationSeconds;
                    const double visibleStart = juce::jlimit (0.0, sourceDuration, static_cast<double> (c.offsetMs) * 0.001);
                    const double clipDuration = static_cast<double> (c.lengthSteps) * 15.0
                                                / static_cast<double> (state.getBpm());
                    const double audibleDuration = juce::jmin (clipDuration, sourceDuration - visibleStart);
                    if (audibleDuration > 0.0 && clipDuration > 0.0)
                    {
                        const double visibleEnd = visibleStart + audibleDuration;
                        firstBin = std::min (visual->peaks.size() - 1,
                                             static_cast<std::size_t> (visibleStart / sourceDuration
                                                                       * static_cast<double> (visual->peaks.size())));
                        endBin = std::min (visual->peaks.size(),
                                           std::max (firstBin + 1,
                                                     static_cast<std::size_t> (std::ceil (visibleEnd / sourceDuration
                                                                          * static_cast<double> (visual->peaks.size())))));
                        visibleWidthRatio = static_cast<float> (audibleDuration / clipDuration);
                    }
                    else
                    {
                        endBin = firstBin;
                    }
                }

                const auto shownBins = endBin - firstBin;
                if (shownBins > 0)
                {
                    waveArea.setWidth (juce::jmax (1.0f, waveArea.getWidth() * visibleWidthRatio));
                    const float columnWidth = waveArea.getWidth() / static_cast<float> (shownBins);
                    g.setColour (col (kBgDeep).withAlpha (0.85f));

                    for (std::size_t i = 0; i < shownBins; ++i)
                    {
                        const float amplitude = juce::jmax (0.04f, visual->peaks[firstBin + i]);
                        const float barHeight = amplitude * halfHeight;
                        const float x = waveArea.getX() + static_cast<float> (i) * columnWidth;
                        g.fillRect (x, centreY - barHeight,
                                    juce::jmax (1.0f, columnWidth - 1.0f), barHeight * 2.0f);
                    }
                }
            }
        }
        else
        {
            g.setColour (col (kBgDeep));
            g.drawText (nameLabel.getText(), rect.reduced (8.0f, 0.0f).withTrimmedRight (6.0f),
                        juce::Justification::centredLeft, true);
        }

        if (c.id == selectedClipId)
        {
            g.setColour (col (kTextPrimary));
            g.drawRect (rect.reduced (1.0f), 2.0f);
        }
    }

    g.setColour (col (kBorderSubtle));
    g.drawHorizontalLine (bounds.getBottom() - 1, 0.0f, static_cast<float> (bounds.getRight()));
    g.drawVerticalLine (kHeaderWidth - 1, 0.0f, static_cast<float> (bounds.getHeight()));

    if (dragMode != DragMode::None && hasInvalidDragCandidate)
    {
        const auto invalidBounds = clipBounds (invalidDragCandidate);
        g.setColour (juce::Colour (0xffe35d5b).withAlpha (0.24f));
        g.fillRect (invalidBounds);
        g.setColour (juce::Colour (0xffe35d5b));
        g.drawRect (invalidBounds, 2.0f);
        g.setFont (makeFont (12.0f, true));
        g.drawText (theme::txt ("Colisão"), invalidBounds.reduced (4.0f),
                    juce::Justification::centred, true);
    }

    g.setColour (col (kBgDeep));
    g.fillRoundedRectangle (meterArea.toFloat(), 3.0f);
    const float meterWidth = juce::jlimit (0.0f, 1.0f, meterLevel) * static_cast<float> (meterArea.getWidth());
    if (meterWidth > 0.0f)
    {
        g.setColour (meterLevel >= 0.95f ? juce::Colour (0xffe35d5b)
                                         : meterLevel >= 0.72f ? juce::Colour (0xffffb74d)
                                                              : juce::Colour (0xff66bb6a));
        g.fillRoundedRectangle (meterArea.withWidth (juce::roundToInt (meterWidth)).toFloat(), 3.0f);
    }

    if (clips.empty())
    {
        g.setColour (col (kTextMuted).withAlpha (0.55f));
        g.setFont (makeFont (12.0f));
        g.drawText (theme::txt ("Duplo clique para criar clipe"),
                    bounds.withTrimmedLeft (kHeaderWidth + kPad), juce::Justification::centred, false);
    }
}

void TrackRowComponent::resized()
{
    using namespace theme;

    auto inner = getLocalBounds().withWidth (kHeaderWidth)
                                 .withTrimmedLeft (kGrid)   // faixa de cor
                                 .reduced (kGrid);

    auto top = inner.removeFromTop (kMinTouch);
    removeButton.setBounds (top.removeFromRight (kMinTouch));
    top.removeFromRight (kGrid);
    soloButton.setBounds (top.removeFromRight (kMinTouch));
    top.removeFromRight (kGrid);
    muteButton.setBounds (top.removeFromRight (kMinTouch));
    top.removeFromRight (kGrid);
    meterArea = top.removeFromRight (56).reduced (2, 15);
    nameLabel.setBounds (top);

    inner.removeFromTop (kGrid);

    auto bottom = inner.removeFromTop (kMinTouch);
    actionButton.setBounds (bottom.removeFromRight (128));
    bottom.removeFromRight (kGrid);
    fader.setBounds (bottom);
}

// ---------------------------------------------------------------------------
// Clipes: geometria e interação (lane = à direita do cabeçalho)
// ---------------------------------------------------------------------------
juce::Rectangle<float> TrackRowComponent::clipBounds (const ClipData& c) const noexcept
{
    // Posição em passos (1/16 de compasso): clipes de áudio cortados começam/terminam no meio de um compasso.
    const float stepW = barWidth() / static_cast<float> (kStepsPerBar);
    return { static_cast<float> (kHeaderWidth) + static_cast<float> (c.startStep) * stepW + 1.0f, 8.0f,
             static_cast<float> (c.lengthSteps) * stepW - 2.0f, static_cast<float> (getHeight()) - 17.0f };
}

int TrackRowComponent::clipIndexAtX (int x) const noexcept
{
    if (x < kHeaderWidth)
        return -1;

    for (std::size_t i = 0; i < clips.size(); ++i)
    {
        const auto rect = clipBounds (clips[i]);
        if (static_cast<float> (x) >= rect.getX() && static_cast<float> (x) < rect.getRight())
            return static_cast<int> (i);
    }

    return -1;
}

void TrackRowComponent::mouseMove (const juce::MouseEvent& event)
{
    const int index = clipIndexAtX (event.x);
    const bool onHandle = index >= 0
                       && (static_cast<float> (event.x) >= clipBounds (clips[static_cast<std::size_t> (index)]).getRight()
                                                           - static_cast<float> (kResizeHandle)
                           || static_cast<float> (event.x) < clipBounds (clips[static_cast<std::size_t> (index)]).getX()
                                                             + static_cast<float> (kResizeHandle));

    setMouseCursor (onHandle ? juce::MouseCursor::LeftRightResizeCursor
                             : (index >= 0 ? juce::MouseCursor::DraggingHandCursor
                                           : juce::MouseCursor::NormalCursor));
}

void TrackRowComponent::mouseDown (const juce::MouseEvent& event)
{
    dragMode = DragMode::None;

    const int index = clipIndexAtX (event.x);
    if (index < 0)
    {
        if (event.mods.isLeftButtonDown() && event.x >= kHeaderWidth && onPlayheadPositionChanged)
            onPlayheadPositionChanged (static_cast<float> (event.x - kHeaderWidth) / barWidth());
        return;
    }

    const auto hit = clips[static_cast<std::size_t> (index)];

    if (event.mods.isPopupMenu())
    {
        showClipMenu (hit.id, juce::jlimit (0, kPlaylistSteps - 1,
                                            static_cast<int> (static_cast<float> (event.x - kHeaderWidth)
                                                              / (barWidth() / static_cast<float> (kStepsPerBar)))));
        return;
    }

    if (! event.mods.isLeftButtonDown())
        return;

    if (onClipSelected)
        onClipSelected (trackId, hit.id);

    dragOriginal = dragPreview = hit;
    hasInvalidDragCandidate = false;
    const auto bounds = clipBounds (hit);
    dragMode = static_cast<float> (event.x) >= bounds.getRight() - static_cast<float> (kResizeHandle) ? DragMode::ResizeRight
             : static_cast<float> (event.x) < bounds.getX() + static_cast<float> (kResizeHandle)       ? DragMode::ResizeLeft
                                                                                                        : DragMode::Move;
}

void TrackRowComponent::mouseDrag (const juce::MouseEvent& event)
{
    if (dragMode == DragMode::None)
        return;

    const int deltaBars = juce::roundToInt (static_cast<float> (event.getDistanceFromDragStartX()) / barWidth());
    const int deltaSteps = juce::roundToInt (static_cast<float> (event.getDistanceFromDragStartX())
                                             / (barWidth() / static_cast<float> (kStepsPerBar)));
    const bool fine = dragOriginal.takeId >= 0;   // áudio: trim em passos (1/16 de compasso)
    const int originalEnd = dragOriginal.endStep();
    ClipData candidate = dragOriginal;
    bool valid = false;

    if (dragMode == DragMode::Move)
    {
        // Anda em compassos inteiros: o clipe de áudio mantém a "fase" (passo dentro do compasso) do corte.
        const int phase = dragOriginal.startStep % kStepsPerBar;
        const int startBar = clip::clampStart (dragOriginal.startBar + deltaBars, dragOriginal.lengthBars);
        const int startStep = juce::jlimit (0, kPlaylistSteps - dragOriginal.lengthSteps, startBar * kStepsPerBar + phase);
        clip::assignSteps (candidate, startStep, startStep + dragOriginal.lengthSteps);
        valid = startStep == dragOriginal.startStep || state.canMoveClipToStep (trackId, dragOriginal.id, startStep);
    }
    else if (dragMode == DragMode::ResizeLeft)
    {
        // Trim esquerdo: o fim fica fixo; o início anda (o áudio cortado continua no arquivo).
        const int step = fine ? juce::jlimit (0, originalEnd - 1, dragOriginal.startStep + deltaSteps)
                              : juce::jlimit (0, originalEnd - kStepsPerBar, dragOriginal.startStep + deltaBars * kStepsPerBar);
        clip::assignSteps (candidate, step, originalEnd);
        valid = step == dragOriginal.startStep || state.canTrimClipStartStep (trackId, dragOriginal.id, step);
    }
    else
    {
        // Trim/redimensionar à direita: o início fica fixo; o fim anda.
        const int end = fine ? juce::jlimit (dragOriginal.startStep + 1, kPlaylistSteps, originalEnd + deltaSteps)
                             : juce::jlimit (dragOriginal.startStep + kStepsPerBar, kPlaylistSteps,
                                             originalEnd + deltaBars * kStepsPerBar);
        clip::assignSteps (candidate, dragOriginal.startStep, end);
        valid = end == originalEnd || state.canTrimClipEndStep (trackId, dragOriginal.id, end);
    }

    // O domínio decide se a posição é válida; uma colisão recebe pré-visualização vermelha.
    if (valid)
    {
        hasInvalidDragCandidate = false;
        if (candidate.startStep != dragPreview.startStep || candidate.lengthSteps != dragPreview.lengthSteps)
        {
            dragPreview = candidate;
            repaint();
        }
    }
    else if (! hasInvalidDragCandidate
             || candidate.startStep != invalidDragCandidate.startStep
             || candidate.lengthSteps != invalidDragCandidate.lengthSteps)
    {
        invalidDragCandidate = candidate;
        hasInvalidDragCandidate = true;
        repaint();
    }
}

void TrackRowComponent::mouseUp (const juce::MouseEvent&)
{
    if (dragMode == DragMode::None)
        return;

    const auto mode = dragMode;
    dragMode = DragMode::None;   // antes de gravar: o refresh disparado pela árvore já recarrega os clipes
    hasInvalidDragCandidate = false;

    if (mode == DragMode::ResizeLeft)
    {
        if (dragPreview.startStep != dragOriginal.startStep)
            state.trimClipStartStep (trackId, dragOriginal.id, dragPreview.startStep);
    }
    else if (mode == DragMode::ResizeRight)
    {
        if (dragPreview.endStep() != dragOriginal.endStep())
            state.trimClipEndStep (trackId, dragOriginal.id, dragPreview.endStep());
    }
    else if (dragPreview.startStep != dragOriginal.startStep)
        state.moveClipToStep (trackId, dragOriginal.id, dragPreview.startStep);

    clips = state.getClips (trackId);
    repaint();
}

void TrackRowComponent::mouseDoubleClick (const juce::MouseEvent& event)
{
    if (event.x < kHeaderWidth || clipIndexAtX (event.x) >= 0)
        return;

    const int bar = juce::jlimit (0, kPlaylistBars - 1,
                                  static_cast<int> (static_cast<float> (event.x - kHeaderWidth) / barWidth()));
    const int room = state.getMaxClipLengthAt (trackId, bar);

    if (room >= kMinClipBars)
        state.addClip (trackId, bar, juce::jmin (kDefaultClipBars, room));
}

void TrackRowComponent::showClipMenu (int clipId, int clickedStep)
{
    // Áudio divide em qualquer passo; padrões (bateria/acordes/melodia) só na linha de um compasso.
    bool canSplit = false;
    int splitStep = clickedStep;
    for (const auto& c : clips)
        if (c.id == clipId)
        {
            if (c.takeId < 0)
                splitStep = ((clickedStep + kStepsPerBar / 2) / kStepsPerBar) * kStepsPerBar;   // linha de compasso mais próxima

            canSplit = splitStep > c.startStep && splitStep < c.endStep();
        }

    juce::PopupMenu menu;
    menu.addItem (2, splitStep % kStepsPerBar == 0
                         ? theme::txt ("Dividir no compasso ") + juce::String (splitStep / kStepsPerBar + 1)
                         : theme::txt ("Dividir aqui"),
                  canSplit);
    menu.addItem (1, theme::txt ("Remover clipe"));

    juce::Component::SafePointer<TrackRowComponent> safeThis (this);
    menu.showMenuAsync (juce::PopupMenu::Options(), [safeThis, clipId, splitStep] (int result)
    {
        if (safeThis == nullptr)
            return;

        if (result == 1)
            safeThis->state.removeClip (safeThis->trackId, clipId);
        else if (result == 2)
            safeThis->state.splitClipAtStep (safeThis->trackId, clipId, splitStep);
    });
}

} // namespace mf

#include "UI/MixerConsoleComponent.h"

#include <cmath>

#include "Core/FaderScale.h"
#include "Core/TrackModel.h"
#include "UI/Theme.h"
#include "UI/TrackPresentation.h"

namespace mf
{
namespace
{
constexpr int kStripW       = 96;
constexpr int kMasterStripW = 176;
constexpr int kGapW         = theme::kGrid;

void styleToggle (juce::TextButton& button, const juce::String& text, juce::uint32 onColour, juce::uint32 onText)
{
    button.setButtonText (text);
    button.setClickingTogglesState (false);   // o estado vem do ProjectState
    button.setColour (juce::TextButton::buttonColourId, theme::col (theme::kBgDeep));
    button.setColour (juce::TextButton::buttonOnColourId, theme::col (onColour));
    button.setColour (juce::TextButton::textColourOffId, theme::col (theme::kTextMuted));
    button.setColour (juce::TextButton::textColourOnId, theme::col (onText));
}

void styleFader (juce::Slider& fader, juce::Colour accent)
{
    fader.setSliderStyle (juce::Slider::LinearVertical);
    fader.setTextBoxStyle (juce::Slider::TextBoxBelow, false, kStripW - 16, 24);
    fader.setTextBoxIsEditable (false);
    fader.setColour (juce::Slider::trackColourId, accent);
    fader.setColour (juce::Slider::backgroundColourId, theme::col (theme::kBorderSubtle));
    fader.setColour (juce::Slider::thumbColourId, theme::col (theme::kTextPrimary));
    fader.textFromValueFunction = [] (double position)
    {
        return MixerConsoleComponent::formatDb (fader::toDecibels (static_cast<float> (position)));
    };
}

void styleKnob (juce::Slider& knob, const juce::String& tooltip)
{
    knob.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    knob.setRange (0.0, 1.0, 0.0);
    knob.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    knob.setDoubleClickReturnValue (true, 0.5);
    knob.setTooltip (tooltip);
    knob.setColour (juce::Slider::rotarySliderFillColourId, theme::col (theme::kTextPrimary));
    knob.setColour (juce::Slider::rotarySliderOutlineColourId, theme::col (theme::kBorderSubtle));
}
} // namespace

juce::String MixerConsoleComponent::formatDb (float db)
{
    return std::isinf (db) ? juce::String ("-inf dB") : juce::String (db, 1) + " dB";
}

// ===========================================================================
// Canal de faixa
// ===========================================================================
class MixerConsoleComponent::Strip final : public juce::Component
{
public:
    Strip (ProjectState& stateToUse, int trackIdToUse)
        : state (stateToUse), trackId (trackIdToUse)
    {
        juce::Colour accent = theme::col (theme::kTextPrimary);
        if (const auto track = state.getTrackById (trackId))
        {
            accent = presentation::colourFor (track->getType());
            name = track->getName();
        }
        colour = accent;

        styleFader (fader, accent);
        fader.setRange (0.0, 1.0, 0.0);
        fader.setDoubleClickReturnValue (true, static_cast<double> (fader::kDefaultPosition));
        fader.onValueChange = [this]
        {
            if (auto track = state.getTrackById (trackId))
                track->setGain (static_cast<float> (fader.getValue()));
        };
        addAndMakeVisible (fader);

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
        refresh();
    }

    [[nodiscard]] int getTrackId() const noexcept { return trackId; }

    void refresh()
    {
        const auto track = state.getTrackById (trackId);
        if (track == nullptr)
            return;

        if (name != track->getName())
        {
            name = track->getName();
            repaint();
        }
        muteButton.setToggleState (track->isMuted(), juce::dontSendNotification);
        soloButton.setToggleState (track->isSolo(), juce::dontSendNotification);
        if (! juce::approximatelyEqual (fader.getValue(), static_cast<double> (track->getGain())))
            fader.setValue (track->getGain(), juce::dontSendNotification);
    }

    void paint (juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat();
        g.setColour (theme::col (theme::kSurfaceBase));
        g.fillRoundedRectangle (bounds, 8.0f);
        g.setColour (colour);
        g.fillRect (bounds.removeFromTop (4.0f));
        g.setColour (theme::col (theme::kTextPrimary));
        g.setFont (theme::makeFont (13.0f, true));
        g.drawFittedText (name, getLocalBounds().reduced (theme::kGrid).removeFromTop (theme::kRowH - 8),
                          juce::Justification::centred, 2);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (theme::kGrid);
        area.removeFromTop (theme::kRowH - 8);
        auto buttons = area.removeFromBottom (theme::kMinTouch);
        area.removeFromBottom (theme::kGrid);
        const int half = buttons.getWidth() / 2;
        muteButton.setBounds (buttons.removeFromLeft (half).reduced (2, 0));
        soloButton.setBounds (buttons.reduced (2, 0));
        fader.setBounds (area);
    }

private:
    ProjectState& state;
    int trackId;
    juce::String name;
    juce::Colour colour;
    juce::Slider fader;
    juce::TextButton muteButton, soloButton;
};

// ===========================================================================
// Canal Master (destacado)
// ===========================================================================
class MixerConsoleComponent::MasterStrip final : public juce::Component
{
public:
    explicit MasterStrip (ProjectState& stateToUse) : state (stateToUse)
    {
        styleFader (fader, theme::col (theme::kTextPrimary));
        // O Master só atenua (ganho 0..1 no ProjectState): o curso vai de -inf até 0 dB.
        fader.setRange (0.0, static_cast<double> (fader::kUnityPosition), 0.0);
        fader.setDoubleClickReturnValue (true, static_cast<double> (fader::kUnityPosition));
        fader.onValueChange = [this]
        {
            state.setMasterGain (fader::toGain (static_cast<float> (fader.getValue())));
        };
        addAndMakeVisible (fader);

        styleKnob (brightnessKnob, theme::txt ("Brilho: menos agudos (esquerda) ou mais agudos (direita)"));
        brightnessKnob.onValueChange = [this]
        {
            state.setMasterBrightness (static_cast<float> (brightnessKnob.getValue()));
        };
        styleKnob (spaceKnob, theme::txt ("Espaço: quanto de reverb entra na mistura"));
        spaceKnob.setDoubleClickReturnValue (true, 0.0);
        spaceKnob.onValueChange = [this]
        {
            state.setMasterSpace (static_cast<float> (spaceKnob.getValue()));
        };
        addAndMakeVisible (brightnessKnob);
        addAndMakeVisible (spaceKnob);

        styleToggle (muteButton, theme::txt ("M"), theme::kStateMute, theme::kTextPrimary);
        muteButton.setTooltip (theme::txt ("Mudo: silencia a saída geral"));
        muteButton.onClick = [this] { state.setMasterMuted (! state.isMasterMuted()); };
        addAndMakeVisible (muteButton);
        refresh();
    }

    void refresh()
    {
        muteButton.setToggleState (state.isMasterMuted(), juce::dontSendNotification);
        const double position = static_cast<double> (fader::fromGain (state.getMasterGain()));
        if (! juce::approximatelyEqual (fader.getValue(), position))
            fader.setValue (position, juce::dontSendNotification);
        if (! juce::approximatelyEqual (brightnessKnob.getValue(), static_cast<double> (state.getMasterBrightness())))
            brightnessKnob.setValue (state.getMasterBrightness(), juce::dontSendNotification);
        if (! juce::approximatelyEqual (spaceKnob.getValue(), static_cast<double> (state.getMasterSpace())))
            spaceKnob.setValue (state.getMasterSpace(), juce::dontSendNotification);
    }

    void paint (juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat();
        g.setColour (theme::col (theme::kSurfaceElevated));
        g.fillRoundedRectangle (bounds, 8.0f);
        g.setColour (theme::col (theme::kTextPrimary));
        g.drawRoundedRectangle (bounds.reduced (0.5f), 8.0f, 1.5f);

        g.setFont (theme::makeFont (13.0f, true));
        g.drawText (theme::txt ("MASTER"), getLocalBounds().reduced (theme::kGrid).removeFromTop (theme::kRowH - 8),
                    juce::Justification::centred, false);

        g.setColour (theme::col (theme::kTextMuted));
        g.setFont (theme::makeFont (11.0f));
        g.drawText (theme::txt ("Brilho"), brightnessLabel, juce::Justification::centred, false);
        g.drawText (theme::txt ("Espaço"), spaceLabel, juce::Justification::centred, false);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (theme::kGrid);
        area.removeFromTop (theme::kRowH - 8);

        auto knobs = area.removeFromTop (theme::kRowH + 16 + 16);
        const int half = knobs.getWidth() / 2;
        auto left = knobs.removeFromLeft (half);
        auto right = knobs;
        brightnessLabel = left.removeFromBottom (16);
        spaceLabel = right.removeFromBottom (16);
        brightnessKnob.setBounds (left.withSizeKeepingCentre (theme::kRowH, theme::kRowH));
        spaceKnob.setBounds (right.withSizeKeepingCentre (theme::kRowH, theme::kRowH));
        area.removeFromTop (theme::kGrid);

        muteButton.setBounds (area.removeFromBottom (theme::kMinTouch).reduced (theme::kGrid, 0));
        area.removeFromBottom (theme::kGrid);
        fader.setBounds (area);
    }

private:
    ProjectState& state;
    juce::Slider fader, brightnessKnob, spaceKnob;
    juce::TextButton muteButton;
    juce::Rectangle<int> brightnessLabel, spaceLabel;
};

// ===========================================================================
// Console
// ===========================================================================
MixerConsoleComponent::MixerConsoleComponent (ProjectState& stateToUse)
    : state (stateToUse)
{
    viewport.setViewedComponent (&stripHolder, false);
    viewport.setScrollBarsShown (false, true);
    addAndMakeVisible (viewport);

    masterStrip = std::make_unique<MasterStrip> (state);
    addAndMakeVisible (*masterStrip);

    rebuildStrips();
    state.getTree().addListener (this);
}

MixerConsoleComponent::~MixerConsoleComponent()
{
    cancelPendingUpdate();
    state.getTree().removeListener (this);
    viewport.setViewedComponent (nullptr, false);
}

void MixerConsoleComponent::rebuildStrips()
{
    strips.clear();
    for (int i = 0; i < state.getNumTracks(); ++i)
        if (const auto track = state.getTrackByIndex (i))
        {
            auto* strip = strips.add (new Strip (state, track->getId()));
            stripHolder.addAndMakeVisible (strip);
        }
    needsRebuild = false;
    resized();
    repaint();
}

void MixerConsoleComponent::refreshStrips()
{
    for (auto* strip : strips)
        strip->refresh();
    masterStrip->refresh();
}

void MixerConsoleComponent::paint (juce::Graphics& g)
{
    g.fillAll (theme::col (theme::kBgDeep));

    if (strips.isEmpty())
    {
        g.setColour (theme::col (theme::kTextMuted));
        g.setFont (theme::makeFont (16.0f));
        g.drawFittedText (theme::txt ("Nenhuma faixa ainda. Adicione faixas na Playlist para mixar aqui."),
                          viewport.getBounds().reduced (theme::kPad), juce::Justification::centred, 2);
    }
}

void MixerConsoleComponent::resized()
{
    auto area = getLocalBounds().reduced (theme::kPad);
    masterStrip->setBounds (area.removeFromRight (kMasterStripW));
    area.removeFromRight (theme::kPad);
    viewport.setBounds (area);

    const int contentW = strips.size() * (kStripW + kGapW);
    const int barH = viewport.getScrollBarThickness();
    const int contentH = area.getHeight() - (contentW > area.getWidth() ? barH : 0);
    stripHolder.setSize (juce::jmax (contentW, area.getWidth()), contentH);

    int x = 0;
    for (auto* strip : strips)
    {
        strip->setBounds (x, 0, kStripW, contentH);
        x += kStripW + kGapW;
    }
}

void MixerConsoleComponent::valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) { triggerAsyncUpdate(); }
void MixerConsoleComponent::valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&)             { needsRebuild = true; triggerAsyncUpdate(); }
void MixerConsoleComponent::valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int)      { needsRebuild = true; triggerAsyncUpdate(); }
void MixerConsoleComponent::valueTreeRedirected (juce::ValueTree&)                               { needsRebuild = true; triggerAsyncUpdate(); }

void MixerConsoleComponent::handleAsyncUpdate()
{
    // Só refaz os canais se o conjunto de faixas mudou de fato (ids na mesma ordem).
    bool same = state.getNumTracks() == strips.size();
    for (int i = 0; same && i < strips.size(); ++i)
    {
        const auto track = state.getTrackByIndex (i);
        same = track != nullptr && track->getId() == strips[i]->getTrackId();
    }

    if (needsRebuild && ! same)
        rebuildStrips();
    needsRebuild = false;
    refreshStrips();
}

} // namespace mf

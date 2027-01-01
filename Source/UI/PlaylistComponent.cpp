#include "UI/PlaylistComponent.h"

#include <cmath>

#include "UI/TrackPresentation.h"
#include "UI/Theme.h"

namespace mf
{
PlaylistComponent::PlaylistComponent (ProjectState& stateToUse)
    : state (stateToUse)
{
    addTrackButton.setButtonText (theme::txt ("+ Adicionar faixa"));
    addTrackButton.setColour (juce::TextButton::buttonColourId, theme::col (theme::kAccent));
    addTrackButton.setColour (juce::TextButton::textColourOffId, theme::col (theme::kBgDeep));
    addTrackButton.onClick = [this] { showAddTrackMenu(); };
    addAndMakeVisible (addTrackButton);

    clearLoopButton.setButtonText (theme::txt ("Limpar loop"));
    clearLoopButton.setTooltip (theme::txt ("Remover a região de loop; Ctrl+clique ou duplo clique na régua também limpa"));
    clearLoopButton.setColour (juce::TextButton::buttonColourId, theme::col (theme::kSurfaceElevated));
    clearLoopButton.setColour (juce::TextButton::textColourOffId, theme::col (theme::kTextPrimary));
    clearLoopButton.onClick = [this] { clearLoopRange(); };
    addChildComponent (clearLoopButton);

    loopRangeLabel.setJustificationType (juce::Justification::centredRight);
    loopRangeLabel.setColour (juce::Label::textColourId, theme::col (theme::kTextMuted));
    loopRangeLabel.setFont (theme::makeFont (13.0f, true));
    addChildComponent (loopRangeLabel);

    viewport.setViewedComponent (&rowsHolder, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (12);
    addAndMakeVisible (viewport);
    addAndMakeVisible (playheadOverlay);   // por último: fica acima de régua e lanes

    state.getTree().addListener (this);
    rebuildRows();
}

PlaylistComponent::~PlaylistComponent()
{
    cancelPendingUpdate();
    state.getTree().removeListener (this);
    viewport.setViewedComponent (nullptr, false);
    rows.clear();
}

// ===========================================================================
// Pintura / layout
// ===========================================================================
void PlaylistComponent::paint (juce::Graphics& g)
{
    using namespace theme;

    g.fillAll (col (kSurfaceBase));

    // Barra de título
    g.setColour (col (kTextPrimary));
    g.setFont (makeFont (22.0f, true));
    g.drawText ("Playlist", getLocalBounds().removeFromTop (kToolbarHeight),
                juce::Justification::centredLeft, false);

    // Régua de compassos
    const auto ruler = getLocalBounds().withTrimmedTop (kToolbarHeight).removeFromTop (kRulerHeight);
    g.setColour (col (kBgDeep));
    g.fillRect (ruler);

    g.setColour (col (kTextMuted));
    g.setFont (makeFont (13.0f));
    g.drawText ("Faixas", ruler.withWidth (TrackRowComponent::kHeaderWidth).reduced (kPad, 0),
                juce::Justification::centredLeft, false);

    const float bw = TrackRowComponent::barWidthFor (laneRowWidth());
    for (int bar = 0; bar < kPlaylistBars; ++bar)
    {
        const int x = TrackRowComponent::kHeaderWidth + juce::roundToInt (static_cast<float> (bar) * bw);

        g.setColour (col (kBorderSubtle));
        g.drawVerticalLine (x, static_cast<float> (ruler.getY()), static_cast<float> (ruler.getBottom()));

        g.setColour (col (kTextMuted));
        g.drawText (juce::String (bar + 1),
                    juce::Rectangle<int> (x + kGrid, ruler.getY(), 48, ruler.getHeight()),
                    juce::Justification::centredLeft, false);
    }

    // Estado vazio: o projeto nasce sem faixas.
    if (rows.isEmpty())
    {
        auto empty = getLocalBounds().withTrimmedTop (kToolbarHeight + kRulerHeight).reduced (kPad * 2);

        g.setColour (col (kTextPrimary));
        g.setFont (makeFont (24.0f, true));
        g.drawText (txt ("Seu projeto está vazio"), empty.removeFromTop (48),
                    juce::Justification::centred, false);

        g.setColour (col (kTextMuted));
        g.setFont (makeFont (16.0f));
        g.drawFittedText (txt ("Toque em \"+ Adicionar faixa\" para escolher por onde começar: "
                               "Bateria, Harmonia, Melodia, Voz ou Amostra."),
                          empty.removeFromTop (64), juce::Justification::centredTop, 2);
    }
}

void PlaylistComponent::resized()
{
    auto area = getLocalBounds();

    auto toolbar = area.removeFromTop (kToolbarHeight);
    addTrackButton.setBounds (toolbar.removeFromRight (192));
    toolbar.removeFromRight (theme::kGrid);
    clearLoopButton.setBounds (toolbar.removeFromRight (112));
    toolbar.removeFromRight (theme::kGrid);
    loopRangeLabel.setBounds (toolbar.removeFromRight (136));
    clearLoopButton.setVisible (loopStartBar >= 0);
    loopRangeLabel.setVisible (loopStartBar >= 0);

    area.removeFromTop (kRulerHeight);
    viewport.setBounds (area);
    playheadOverlay.setBounds (getLocalBounds().withTrimmedTop (kToolbarHeight));

    layoutRows();
    updatePlayheadX();
    updateLoopRangeOverlay();
}

int PlaylistComponent::laneRowWidth() const
{
    return juce::jmax (1, viewport.getMaximumVisibleWidth());
}

void PlaylistComponent::PlayheadOverlay::setLineX (int newX)
{
    if (newX == lineX)
        return;

    repaint (juce::Rectangle<int> (lineX - 6, 0, 12, getHeight()));   // apaga a posição antiga
    lineX = newX;
    repaint (juce::Rectangle<int> (lineX - 6, 0, 12, getHeight()));
}

void PlaylistComponent::PlayheadOverlay::setLoopRange (int startX, int endX)
{
    if (startX == loopStartX && endX == loopEndX)
        return;

    loopStartX = startX;
    loopEndX = endX;
    repaint();
}

void PlaylistComponent::PlayheadOverlay::paint (juce::Graphics& g)
{
    if (loopStartX >= 0 && loopEndX > loopStartX)
    {
        const auto selection = juce::Rectangle<int> (loopStartX, 0, loopEndX - loopStartX, getHeight());
        g.setColour (theme::col (theme::kAccent).withAlpha (0.10f));
        g.fillRect (selection);
        g.setColour (theme::col (theme::kAccent).withAlpha (0.75f));
        g.drawVerticalLine (loopStartX, 0.0f, static_cast<float> (getHeight()));
        g.drawVerticalLine (loopEndX, 0.0f, static_cast<float> (getHeight()));
    }

    if (lineX < TrackRowComponent::kHeaderWidth)
        return;

    g.setColour (theme::col (theme::kTextPrimary));
    g.fillRect (lineX - 1, 0, 2, getHeight());

    juce::Path marker;   // triângulo plano na régua
    marker.addTriangle (static_cast<float> (lineX - 6), 0.0f, static_cast<float> (lineX + 6), 0.0f,
                        static_cast<float> (lineX), 9.0f);
    g.fillPath (marker);
}

void PlaylistComponent::updatePlayheadX()
{
    const float bw = TrackRowComponent::barWidthFor (laneRowWidth());
    playheadOverlay.setLineX (TrackRowComponent::kHeaderWidth + juce::roundToInt (playheadBars * bw));
}

int PlaylistComponent::barAtX (int x) const noexcept
{
    const float barWidth = TrackRowComponent::barWidthFor (laneRowWidth());
    const int bar = static_cast<int> (static_cast<float> (x - TrackRowComponent::kHeaderWidth) / barWidth);
    return juce::jlimit (0, kPlaylistBars - 1, bar);
}

float PlaylistComponent::barsAtX (int x) const noexcept
{
    const float barWidth = TrackRowComponent::barWidthFor (laneRowWidth());
    const float rawStep = static_cast<float> (x - TrackRowComponent::kHeaderWidth)
                          / barWidth * static_cast<float> (kStepsPerBar);
    const int step = juce::jlimit (0, kPlaylistSteps - 1, static_cast<int> (rawStep));
    return static_cast<float> (step) / static_cast<float> (kStepsPerBar);
}

void PlaylistComponent::updateLoopRangeOverlay()
{
    if (loopStartBar < 0 || loopEndBar <= loopStartBar)
    {
        playheadOverlay.setLoopRange (-1, -1);
        return;
    }

    const float barWidth = TrackRowComponent::barWidthFor (laneRowWidth());
    const int startX = TrackRowComponent::kHeaderWidth + juce::roundToInt (loopStartBar * barWidth);
    const int endX = TrackRowComponent::kHeaderWidth + juce::roundToInt (loopEndBar * barWidth);
    playheadOverlay.setLoopRange (startX, endX);
}

void PlaylistComponent::updateLoopRangeFromDrag (int x)
{
    if (loopAnchorBar < 0)
        return;

    const int bar = barAtX (x);
    loopStartBar = juce::jmin (loopAnchorBar, bar);
    loopEndBar = juce::jmax (loopAnchorBar, bar) + 1;
    loopRangeLabel.setText (theme::txt ("Loop ") + juce::String (loopStartBar + 1)
                                + juce::String::charToString (0x2013)
                                + juce::String (loopEndBar),
                            juce::dontSendNotification);
    clearLoopButton.setVisible (true);
    loopRangeLabel.setVisible (true);
    updateLoopRangeOverlay();
}

void PlaylistComponent::clearLoopRange()
{
    loopStartBar = -1;
    loopEndBar = -1;
    loopAnchorBar = -1;
    loopDragStartX = -1;
    selectingLoopRange = false;
    loopDragMoved = false;
    clearLoopButton.setVisible (false);
    loopRangeLabel.setVisible (false);
    updateLoopRangeOverlay();

    if (onLoopRangeChanged)
        onLoopRangeChanged (-1, -1);
}

void PlaylistComponent::setPlayheadBars (float bars)
{
    playheadBars = juce::jlimit (0.0f, static_cast<float> (kPlaylistBars), bars);
    updatePlayheadX();
}

void PlaylistComponent::setTrackMeterLevels (const std::array<float, kMaxPlaylistTracks>& levels)
{
    for (auto* row : rows)
    {
        const int slot = state.indexOfTrack (row->getTrackId());
        row->setMeterLevel (slot >= 0 && slot < kMaxPlaylistTracks
                                ? levels[static_cast<std::size_t> (slot)]
                                : 0.0f);
    }
}

void PlaylistComponent::mouseDown (const juce::MouseEvent& event)
{
    if (! event.mods.isLeftButtonDown()
        || event.y < kToolbarHeight || event.y >= kToolbarHeight + kRulerHeight
        || event.x < TrackRowComponent::kHeaderWidth)
        return;

    if (event.mods.isCtrlDown() || event.getNumberOfClicks() > 1)
    {
        clearLoopRange();
        return;
    }

    selectingLoopRange = true;
    loopAnchorBar = barAtX (event.x);
    loopDragStartX = event.x;
    loopDragMoved = false;
}

void PlaylistComponent::mouseDrag (const juce::MouseEvent& event)
{
    if (selectingLoopRange)
    {
        if (! loopDragMoved && std::abs (event.x - loopDragStartX) >= 4)
            loopDragMoved = true;

        if (! loopDragMoved)
            return;

        updateLoopRangeFromDrag (event.x);
    }
}

void PlaylistComponent::mouseUp (const juce::MouseEvent& event)
{
    if (! selectingLoopRange)
        return;

    selectingLoopRange = false;
    loopAnchorBar = -1;
    loopDragStartX = -1;

    if (loopDragMoved)
    {
        if (onLoopRangeChanged)
            onLoopRangeChanged (loopStartBar, loopEndBar);
    }
    else if (onPlayheadPositionChanged)
    {
        onPlayheadPositionChanged (barsAtX (event.x));
    }

    loopDragMoved = false;
}

void PlaylistComponent::mouseDoubleClick (const juce::MouseEvent& event)
{
    if (event.mods.isLeftButtonDown()
        && event.y >= kToolbarHeight && event.y < kToolbarHeight + kRulerHeight
        && event.x >= TrackRowComponent::kHeaderWidth)
        clearLoopRange();
}

void PlaylistComponent::layoutRows()
{
    const int width = juce::jmax (1, viewport.getMaximumVisibleWidth());
    rowsHolder.setSize (width, juce::jmax (1, rows.size() * TrackRowComponent::kHeight));

    for (int i = 0; i < rows.size(); ++i)
        rows[i]->setBounds (0, i * TrackRowComponent::kHeight, width, TrackRowComponent::kHeight);
}

// ===========================================================================
// Reatividade (message thread)
// ===========================================================================
void PlaylistComponent::refreshRowForTrackNode (const juce::ValueTree& trackNode)
{
    const int id = static_cast<int> (trackNode.getProperty (IDs::trackId, -1));

    for (auto* row : rows)
    {
        if (row->getTrackId() == id)
        {
            row->refreshFromState();
            break;
        }
    }
}

void PlaylistComponent::valueTreePropertyChanged (juce::ValueTree& changedTree, const juce::Identifier& property)
{
    if (changedTree.hasType (IDs::playlistTrack) && (property == IDs::trackSolo || property == IDs::trackMuted))
    {
        for (auto* row : rows)   // o Solo de uma faixa muda o aspecto de todas as outras
            row->refreshFromState();
    }
    else if (changedTree.hasType (IDs::playlistTrack))
        refreshRowForTrackNode (changedTree);
    else if (changedTree.hasType (IDs::clip))
        refreshRowForTrackNode (changedTree.getParent());   // mover / redimensionar (inclui undo)
}

void PlaylistComponent::valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child)
{
    // Também cobre carregar projeto: a raiz troca o nó PLAYLIST inteiro.
    if (parent.hasType (IDs::playlist) || child.hasType (IDs::playlist))
        triggerAsyncUpdate();
    else if (parent.hasType (IDs::playlistTrack) && child.hasType (IDs::clip))
        refreshRowForTrackNode (parent);
}

void PlaylistComponent::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int)
{
    if (parent.hasType (IDs::playlist) || child.hasType (IDs::playlist))
        triggerAsyncUpdate();
    else if (parent.hasType (IDs::playlistTrack) && child.hasType (IDs::clip))
    {
        const int removedTrackId = static_cast<int> (parent.getProperty (IDs::trackId, -1));
        const int removedClipId = static_cast<int> (child.getProperty (IDs::clipId, -1));
        if (removedTrackId == selectedClipTrackId && removedClipId == selectedClipId)
        {
            selectedClipTrackId = -1;
            selectedClipId = -1;
            if (onClipSelected)
                onClipSelected (-1, -1);
        }
        refreshRowForTrackNode (parent);
    }
}

void PlaylistComponent::valueTreeRedirected (juce::ValueTree&)
{
    triggerAsyncUpdate();
}

void PlaylistComponent::handleAsyncUpdate()
{
    const int previousCount = rows.size();
    rebuildRows();

    // Evita manter uma seleção apontando para faixa/clipe removido ou substituído.
    bool selectionExists = false;
    if (selectedClipTrackId >= 0 && state.indexOfTrack (selectedClipTrackId) >= 0)
        for (const auto& clip : state.getClips (selectedClipTrackId))
            if (clip.id == selectedClipId)
            {
                selectionExists = true;
                break;
            }

    if (! selectionExists && selectedClipId >= 0)
    {
        selectedClipTrackId = -1;
        selectedClipId = -1;
        if (onClipSelected)
            onClipSelected (-1, -1);
    }

    // Faixa nova => rola até ela.
    if (rows.size() > previousCount)
        viewport.setViewPosition (0, juce::jmax (0, rowsHolder.getHeight() - viewport.getHeight()));
}

void PlaylistComponent::rebuildRows()
{
    rows.clear();

    for (int i = 0; i < state.getNumTracks(); ++i)
    {
        if (const auto track = state.getTrackByIndex (i))
        {
            auto* row = rows.add (new TrackRowComponent (state, *track));
            row->onTrackSelected = [this] (TrackType type)
            {
                if (onTrackSelected)
                    onTrackSelected (type);
            };
            row->onAction = [this] (TrackAction action, int trackId)
            {
                if (onTrackAction)
                    onTrackAction (action, trackId);
            };
            row->onClipSelected = [this] (int trackId, int clipId)
            {
                selectedClipTrackId = trackId;
                selectedClipId = clipId;

                for (auto* currentRow : rows)
                    currentRow->setSelectedClipId (currentRow->getTrackId() == trackId ? clipId : -1);

                if (onClipSelected)
                    onClipSelected (trackId, clipId);
            };
            row->onPlayheadPositionChanged = [this] (float bars)
            {
                if (onPlayheadPositionChanged)
                    onPlayheadPositionChanged (bars);
            };
            row->setSelectedClipId (selectedClipTrackId == row->getTrackId() ? selectedClipId : -1);
            rowsHolder.addAndMakeVisible (row);
        }
    }

    addTrackButton.setEnabled (state.getNumTracks() < kMaxPlaylistTracks);
    layoutRows();
    repaint();
}

void PlaylistComponent::showAddTrackMenu()
{
    juce::PopupMenu menu;

    for (int type = 0; type < kNumTrackTypes; ++type)
    {
        juce::PopupMenu::Item item (presentation::typeLabel (static_cast<TrackType> (type)));
        item.itemID = 1 + type;
        item.colour = presentation::colourFor (static_cast<TrackType> (type));
        menu.addItem (item);
    }

    juce::Component::SafePointer<PlaylistComponent> safeThis (this);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addTrackButton),
                        [safeThis] (int result)
                        {
                            if (safeThis == nullptr || result <= 0)
                                return;

                            safeThis->state.addTrack (static_cast<TrackType> (result - 1));
                        });
}

} // namespace mf

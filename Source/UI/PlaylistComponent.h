#pragma once

#include <array>
#include <functional>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "Core/ProjectState.h"
#include "UI/TrackRowComponent.h"

namespace mf
{
/**
 * PlaylistComponent — Arrangement View (a "tela" do projeto).
 *
 *   [ Playlist                                   [ + Adicionar faixa ] ]
 *   [ Faixas | 1 | 2 | 3 | ...   (régua de compassos)                  ]
 *   [ cabeçalho  | lane      ]  <- uma TrackRowComponent por faixa      ]
 *   [ ...                                                               ]
 *
 * Nasce VAZIA. Reativa: escuta o ValueTree do ProjectState e reconstrói as
 * linhas quando a lista de faixas muda (de forma assíncrona, para nunca
 * destruir uma linha dentro do próprio callback de clique). Mudanças de nome /
 * fader apenas atualizam a linha afetada. A Playlist nunca fala com a engine:
 * só grava no ProjectState.
 */
class PlaylistComponent final : public juce::Component,
                                private juce::ValueTree::Listener,
                                private juce::AsyncUpdater
{
public:
    explicit PlaylistComponent (ProjectState& stateToUse);
    ~PlaylistComponent() override;

    /** Botão de ação de alguma faixa foi acionado: (ação do domínio, trackId). */
    std::function<void (TrackAction, int)> onTrackAction;
    /** Faixa selecionada pelo botão de ação: tipo da faixa. */
    std::function<void (TrackType)> onTrackSelected;
    /** Clipe selecionado na Playlist: (trackId, clipId). */
    std::function<void (int, int)> onClipSelected;
    /** Região de loop selecionada na régua: início inclusivo e fim exclusivo em compassos. */
    std::function<void (int, int)> onLoopRangeChanged;
    /** Clique simples na régua ou numa lane: posição do playhead em compassos. */
    std::function<void (float)> onPlayheadPositionChanged;

    /** Posição do playhead em compassos, 0 <= bars < kPlaylistBars (fracionária). Barato:
     *  só repinta o overlay quando o pixel muda. Chamado pela message thread (timer da UI). */
    void setPlayheadBars (float bars);
    void setTrackMeterLevels (const std::array<float, kMaxPlaylistTracks>& levels);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    static constexpr int kToolbarHeight = 48;
    static constexpr int kRulerHeight   = 32;

    void handleAsyncUpdate() override;
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;
    void valueTreeRedirected (juce::ValueTree&) override;

    /** Linha fina e transparente ao mouse por cima da régua + lanes. */
    class PlayheadOverlay final : public juce::Component
    {
    public:
        PlayheadOverlay() { setInterceptsMouseClicks (false, false); }
        void setLineX (int newX);
        void setLoopRange (int startX, int endX);
        void paint (juce::Graphics&) override;
    private:
        int lineX { -1 };
        int loopStartX { -1 };
        int loopEndX { -1 };
    };

    [[nodiscard]] int laneRowWidth() const;      // largura das linhas (== régua)
    [[nodiscard]] int barAtX (int x) const noexcept;
    [[nodiscard]] float barsAtX (int x) const noexcept;
    void updatePlayheadX();
    void updateLoopRangeOverlay();
    void updateLoopRangeFromDrag (int x);
    void clearLoopRange();
    void refreshRowForTrackNode (const juce::ValueTree& trackNode);

    void rebuildRows();
    void layoutRows();
    void showAddTrackMenu();

    ProjectState& state;
    juce::TextButton addTrackButton;
    juce::TextButton clearLoopButton;
    juce::Label loopRangeLabel;
    juce::Viewport viewport;
    juce::Component rowsHolder;
    juce::OwnedArray<TrackRowComponent> rows;
    PlayheadOverlay playheadOverlay;
    float playheadBars { 0.0f };
    int loopStartBar { -1 };
    int loopEndBar { -1 };
    int loopAnchorBar { -1 };
    int loopDragStartX { -1 };
    bool selectingLoopRange { false };
    bool loopDragMoved { false };
    int selectedClipTrackId { -1 };
    int selectedClipId { -1 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlaylistComponent)
};
} // namespace mf

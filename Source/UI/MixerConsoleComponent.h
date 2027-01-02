#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Core/ProjectState.h"

namespace mf
{
/**
 * Console de mixagem: um canal vertical por faixa (nome, cor semântica, fader em dB,
 * Mudo, Solo) e o canal Master destacado (fader + macros "Brilho" e "Espaço").
 *
 * Não guarda estado próprio: lê e grava SOMENTE no ProjectState (message thread).
 * Quem fala com o motor de áudio continua sendo o MainProcessor, via fila lock-free.
 * O componente vive o tempo todo dentro do MainEditor (só é mostrado/escondido), então
 * alternar entre Playlist e Mixer não recria nem perde nada da sessão.
 */
class MixerConsoleComponent final : public juce::Component,
                                    private juce::ValueTree::Listener,
                                    private juce::AsyncUpdater
{
public:
    explicit MixerConsoleComponent (ProjectState& stateToUse);
    ~MixerConsoleComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** Texto do fader em dB ("-inf dB" no mínimo). Exposto para teste. */
    [[nodiscard]] static juce::String formatDb (float db);

private:
    class Strip;
    class MasterStrip;

    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;
    void valueTreeRedirected (juce::ValueTree&) override;
    void handleAsyncUpdate() override;

    void rebuildStrips();
    void refreshStrips();

    ProjectState& state;
    juce::Viewport viewport;
    juce::Component stripHolder;
    juce::OwnedArray<Strip> strips;
    std::unique_ptr<MasterStrip> masterStrip;
    bool needsRebuild { true };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixerConsoleComponent)
};

} // namespace mf

#include "UI/MainEditor.h"

#include "UI/TrackPresentation.h"

namespace mf
{
namespace
{
using namespace theme;

constexpr const char* kNoteNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

} // namespace

// ===========================================================================
MainEditor::MainEditor (MainProcessor& processorToEdit)
    : juce::AudioProcessorEditor (processorToEdit),
      engine (processorToEdit),
      state (processorToEdit.getProjectState()),
      playlist (processorToEdit.getProjectState()),
      mixer (processorToEdit.getProjectState()),
      stepGrid (processorToEdit.getProjectState(), processorToEdit.getSampleManager(),
                processorToEdit.getSampleRate()),
      smartChords (processorToEdit.getProjectState(), processorToEdit),
      pianoRoll (processorToEdit.getProjectState(), processorToEdit),
      voiceRecorder (processorToEdit),
      sampleEditor (processorToEdit)
{
    setLookAndFeel (&laf);

    // ----- Transporte -----
    addKeyListener (this);

    brandLabel.setText ("M.F. DAW", juce::dontSendNotification);
    brandLabel.setFont (makeFont (22.0f, true));
    brandLabel.setColour (juce::Label::textColourId, col (kAccent));
    addAndMakeVisible (brandLabel);

    playButton.setComponentID ("transport-play");
    playButton.onClick = [this] { state.setPlaying (true); };
    playButton.setTooltip (txt ("Reproduzir"));
    addAndMakeVisible (playButton);

    pauseButton.setComponentID ("transport-pause");
    pauseButton.onClick = [this] { state.setPlaying (false); };
    pauseButton.setTooltip (txt ("Pausar"));
    addAndMakeVisible (pauseButton);

    stopButton.setComponentID ("transport-stop");
    stopButton.onClick = [this]
    {
        engine.requestStop();
        state.setPlaying (false);
        lastPlayheadBars = 0.0f;
        playlist.setPlayheadBars (lastPlayheadBars);
    };
    stopButton.setTooltip (txt ("Parar e voltar ao início do projeto"));
    addAndMakeVisible (stopButton);

    bpmSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    bpmSlider.setRange (kMinBpm, kMaxBpm, 1.0);
    bpmSlider.setTextValueSuffix (" BPM");
    bpmSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 84, kRowH);
    bpmSlider.onValueChange = [this] { state.setBpm (static_cast<int> (bpmSlider.getValue())); };
    addAndMakeVisible (bpmSlider);

    for (int scaleIndex = 0; scaleIndex < 2; ++scaleIndex)
        for (int root = 0; root < 12; ++root)
            keyBox.addItem (juce::String (kNoteNames[root]) + (scaleIndex == 0 ? " Maior" : " Menor"),
                            1 + root + 12 * scaleIndex);

    keyBox.onChange = [this]
    {
        const int id = keyBox.getSelectedId();

        if (id > 0)
            state.setKey ((id - 1) % 12, (id - 1) >= 12 ? Scale::Minor : Scale::Major);
    };
    addAndMakeVisible (keyBox);

    // ----- Playlist (única área de conteúdo ao iniciar) -----
    playlist.onTrackSelected = [this] (TrackType type) { handleTrackSelected (type); };
    playlist.onTrackAction = [this] (TrackAction action, int trackId) { handleTrackAction (action, trackId); };
    playlist.onClipSelected = [this] (int trackId, int clipId)
    {
        voiceRecorder.setSelectedClip (trackId, clipId);
        sampleEditor.setSelectedClip (trackId, clipId);
    };
    playlist.onLoopRangeChanged = [this] (int startBar, int endBar)
    {
        engine.setLoopRange (startBar, endBar);
    };
    playlist.onPlayheadPositionChanged = [this] (float bars)
    {
        const int step = juce::jlimit (0, kPlaylistSteps - 1,
                                       juce::roundToInt (bars * static_cast<float> (kStepsPerBar)));
        lastPlayheadBars = static_cast<float> (step) / static_cast<float> (kStepsPerBar);
        playlist.setPlayheadBars (lastPlayheadBars);
        stepGrid.setPlayheadStep (step % kStepsPerBar);
        engine.setPlayheadStep (step);
    };
    addAndMakeVisible (playlist);

    // ----- Projeto: Novo / Abrir / Salvar (+ nome e indicador de alterações) -----
    newButton.setButtonText (txt ("Novo"));
    openButton.setButtonText (txt ("Abrir"));
    saveButton.setButtonText (txt ("Salvar"));
    newButton.setTooltip (txt ("Novo projeto (Ctrl+N)"));
    openButton.setTooltip (txt ("Abrir projeto .mfdaw (Ctrl+O)"));
    saveButton.setTooltip (txt ("Salvar projeto (Ctrl+S)"));
    newButton.onClick = [this] { newProject(); };
    openButton.onClick = [this] { openProject(); };
    saveButton.onClick = [this] { saveProject (false); };
    addAndMakeVisible (newButton);
    addAndMakeVisible (openButton);
    addAndMakeVisible (saveButton);
    projectLabel.setFont (makeFont (14.0f));
    projectLabel.setColour (juce::Label::textColourId, col (kTextMuted));
    projectLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (projectLabel);

    // ----- Alternância Playlist (Arranjo) <-> Mixer (Console) -----
    // Os dois componentes vivem o tempo todo; só muda qual está visível.
    const auto styleView = [] (juce::TextButton& button, const char* text)
    {
        button.setButtonText (txt (text));
        button.setClickingTogglesState (false);
        button.setColour (juce::TextButton::buttonColourId, col (kSurfaceElevated));
        button.setColour (juce::TextButton::buttonOnColourId, col (kTextPrimary));
        button.setColour (juce::TextButton::textColourOffId, col (kTextMuted));
        button.setColour (juce::TextButton::textColourOnId, col (kBgDeep));
    };
    styleView (playlistViewButton, "Arranjo");
    styleView (mixerViewButton, "Mixer");
    playlistViewButton.onClick = [this] { setMixerView (false); };
    mixerViewButton.onClick = [this] { setMixerView (true); };
    addAndMakeVisible (playlistViewButton);
    addAndMakeVisible (mixerViewButton);
    addChildComponent (mixer);
    playlistViewButton.setToggleState (true, juce::dontSendNotification);

    // ----- Gaveta do editor da faixa (oculta até o usuário acionar uma faixa) -----
    closeDetailButton.setButtonText (txt ("Fechar editor"));
    closeDetailButton.onClick = [this] { closeDetailPanel(); };
    addChildComponent (closeDetailButton);

    addChildComponent (stepGrid);
    addChildComponent (smartChords);
    addChildComponent (pianoRoll);
    addChildComponent (voiceRecorder);
    addChildComponent (sampleEditor);
    addChildComponent (placeholder);

    // ----- Reatividade -----
    state.getTree().addListener (this);
    state.getSession().addListener (this);
    refreshFromState();
    startTimerHz (30); // atualiza o playhead (lido de um std::atomic<int>)

    setResizable (true, true);
    setResizeLimits (1280, 640, 4096, 2304);
    setSize (1360, 800);
}

MainEditor::~MainEditor()
{
    removeKeyListener (this);
    stopTimer();
    state.getTree().removeListener (this);
    state.getSession().removeListener (this);
    setLookAndFeel (nullptr);
}

// ===========================================================================
// Janela hospedeira: tela cheia no Standalone
// ===========================================================================
void MainEditor::parentHierarchyChanged()
{
    if (fullScreenRequested)
        return;

    // No Standalone o pai é a janela do JUCE (DocumentWindow). Como VST3 o pai é
    // a janela do host e nada acontece: quem manda no tamanho é o host.
    if (auto* window = findParentComponentOfClass<juce::DocumentWindow>())
    {
        fullScreenRequested = true;

        juce::Component::SafePointer<juce::DocumentWindow> safeWindow (window);
        juce::MessageManager::callAsync ([safeWindow]
        {
            if (safeWindow != nullptr)
                safeWindow->setFullScreen (true);
        });
    }
}

// ===========================================================================
// Layout e pintura
// ===========================================================================
void MainEditor::paint (juce::Graphics& g)
{
    g.fillAll (col (kBgDeep));
    g.setColour (col (kSurfaceBase));
    g.fillRect (getLocalBounds().removeFromTop (kRowH + kPad * 2));
    g.setColour (col (kBorderSubtle));
    g.drawHorizontalLine (kRowH + kPad * 2 - 1, 0.0f, static_cast<float> (getWidth()));

    if (! masterMeterArea.isEmpty())
    {
        const auto label = masterMeterArea.withTrimmedBottom (masterMeterArea.getHeight() - 14);
        g.setColour (col (kTextMuted));
        g.setFont (makeFont (11.0f, true));
        g.drawText (txt ("MASTER"), label, juce::Justification::centredLeft, false);

        auto bar = masterMeterArea.withTrimmedTop (17).withTrimmedRight (42).reduced (0, 5);
        g.setColour (col (kBgDeep));
        g.fillRoundedRectangle (bar.toFloat(), 3.0f);
        const float levelWidth = juce::jlimit (0.0f, 1.0f, masterMeterLevel)
                                 * static_cast<float> (bar.getWidth());
        if (levelWidth > 0.0f)
        {
            g.setColour (masterMeterLevel >= 0.95f ? juce::Colour (0xffe35d5b)
                                                   : masterMeterLevel >= 0.72f ? juce::Colour (0xffffb74d)
                                                                              : juce::Colour (0xff66bb6a));
            g.fillRoundedRectangle (bar.withWidth (juce::roundToInt (levelWidth)).toFloat(), 3.0f);
        }

        if (juce::Time::getMillisecondCounterHiRes() < masterClipIndicatorUntilMs)
        {
            g.setColour (juce::Colour (0xffff5252));
            g.drawText (txt ("CLIP"), masterMeterArea.removeFromRight (40),
                        juce::Justification::centredRight, false);
        }
    }

    if (! detailOpen || mixerView)
        return;

    g.setColour (col (kSurfaceBase));
    g.fillRoundedRectangle (detailArea.toFloat(), 8.0f);
    g.setColour (col (kBorderSubtle));
    g.drawRoundedRectangle (detailArea.toFloat().reduced (0.5f), 8.0f, 1.0f);

    if (const auto track = state.getTrackById (detailTrackId))
    {
        g.setColour (presentation::colourFor (track->getType()));
        g.setFont (makeFont (18.0f, true));
        g.drawText (track->getName(), detailArea.reduced (kPad).removeFromTop (kRowH).withTrimmedRight (152),
                    juce::Justification::centredLeft, true);
    }
}

void MainEditor::resized()
{
    auto area = getLocalBounds().reduced (kPad);

    // --- Barra de transporte ---
    auto transport = area.removeFromTop (kRowH);
    brandLabel.setBounds (transport.removeFromLeft (112));
    transport.removeFromLeft (kPad);
    playButton.setBounds (transport.removeFromLeft (48));
    transport.removeFromLeft (kGrid);
    pauseButton.setBounds (transport.removeFromLeft (48));
    transport.removeFromLeft (kGrid);
    stopButton.setBounds (transport.removeFromLeft (48));
    transport.removeFromLeft (kPad);
    bpmSlider.setBounds (transport.removeFromLeft (184));
    transport.removeFromLeft (kPad);
    keyBox.setBounds (transport.removeFromLeft (128));
    transport.removeFromLeft (kPad);
    playlistViewButton.setBounds (transport.removeFromLeft (96));
    transport.removeFromLeft (kGrid);
    mixerViewButton.setBounds (transport.removeFromLeft (96));
    transport.removeFromLeft (kPad);
    masterMeterArea = transport.removeFromRight (168);
    transport.removeFromRight (kPad);
    newButton.setBounds (transport.removeFromLeft (64));
    transport.removeFromLeft (kGrid);
    openButton.setBounds (transport.removeFromLeft (64));
    transport.removeFromLeft (kGrid);
    saveButton.setBounds (transport.removeFromLeft (64));
    transport.removeFromLeft (kPad);
    projectLabel.setBounds (transport);

    area.removeFromTop (kPad);

    // --- Visão Mixer: ocupa toda a área; a gaveta e a Playlist ficam guardadas (não destruídas) ---
    if (mixerView)
    {
        detailArea = {};
        mixer.setBounds (area);
        return;
    }

    // --- Gaveta (embaixo) + Playlist (resto) ---
    if (detailOpen)
    {
        const int detailHeight = juce::jmin (area.getHeight() / 2, juce::jmax (320, area.getHeight() * 55 / 100));
        detailArea = area.removeFromBottom (detailHeight);
        area.removeFromBottom (kPad);

        auto inner = detailArea.reduced (kPad);
        auto header = inner.removeFromTop (kRowH);
        closeDetailButton.setBounds (header.removeFromRight (144));
        inner.removeFromTop (kGrid);

        stepGrid.setBounds (inner);
        smartChords.setBounds (inner);
        pianoRoll.setBounds (inner);
        voiceRecorder.setBounds (inner);
        sampleEditor.setBounds (inner);
        placeholder.setBounds (inner);
    }
    else
    {
        detailArea = {};
    }

    playlist.setBounds (area);
}

// ===========================================================================
// Gaveta do editor da faixa
// ===========================================================================
void MainEditor::handleTrackAction (TrackAction action, int trackId)
{
    // Acionar a mesma faixa duas vezes fecha a gaveta.
    if (detailOpen && detailTrackId == trackId)
    {
        closeDetailPanel();
        return;
    }

    detailOpen = true;
    detailTrackId = trackId;
    detailAction = action;
    updateDetailPanel();
    resized();
    repaint();
}

void MainEditor::handleTrackSelected (TrackType type)
{
    switch (type)
    {
        case TrackType::Drum:
            detailAction = TrackAction::OpenStepSequencer;
            break;
        case TrackType::Harmony:
            detailAction = TrackAction::OpenSmartChords;
            break;
        case TrackType::Melody:
            detailAction = TrackAction::OpenPianoRoll;
            break;
        case TrackType::Record:
            detailAction = TrackAction::ToggleRecording;
            break;
        case TrackType::Sample:
            detailAction = TrackAction::OpenSampleEditor;
            break;
    }

    updateDetailPanel();
}

void MainEditor::closeDetailPanel()
{
    detailOpen = false;
    detailTrackId = -1;
    updateDetailPanel();
    resized();
    repaint();
}

void MainEditor::setMixerView (bool showMixer)
{
    if (mixerView == showMixer)
        return;

    mixerView = showMixer;
    playlistViewButton.setToggleState (! mixerView, juce::dontSendNotification);
    mixerViewButton.setToggleState (mixerView, juce::dontSendNotification);
    playlist.setVisible (! mixerView);
    mixer.setVisible (mixerView);
    updateDetailPanel();
    resized();
    repaint();
}

void MainEditor::updateDetailPanel()
{
    const bool drawerShown = detailOpen && ! mixerView;
    closeDetailButton.setVisible (drawerShown);
    stepGrid.setVisible (drawerShown && detailAction == TrackAction::OpenStepSequencer);
    smartChords.setVisible (drawerShown && detailAction == TrackAction::OpenSmartChords);
    smartChords.setTrackId (drawerShown && detailAction == TrackAction::OpenSmartChords ? detailTrackId : -1);
    pianoRoll.setVisible (drawerShown && detailAction == TrackAction::OpenPianoRoll);
    pianoRoll.setTrackId (drawerShown && detailAction == TrackAction::OpenPianoRoll ? detailTrackId : -1);
    voiceRecorder.setTrackId (drawerShown && detailAction == TrackAction::ToggleRecording ? detailTrackId : -1);
    voiceRecorder.setVisible (drawerShown && detailAction == TrackAction::ToggleRecording);

    sampleEditor.setTrackId (drawerShown && detailAction == TrackAction::OpenSampleEditor ? detailTrackId : -1);
    sampleEditor.setVisible (drawerShown && detailAction == TrackAction::OpenSampleEditor);
    placeholder.setVisible (false);
}

// ===========================================================================
// Reatividade
// ===========================================================================
void MainEditor::valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) { refreshFromState(); }
void MainEditor::valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&)             { refreshFromState(); }
void MainEditor::valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int)      { refreshFromState(); }
void MainEditor::valueTreeRedirected (juce::ValueTree&)                               { refreshFromState(); }

void MainEditor::timerCallback()
{
    const int step = engine.getPlayheadStep();
    stepGrid.setPlayheadStep (step);

    // Playhead global: compasso (atomic escrito pela audio thread) + fração do passo.
    // Pausado (step < 0) mantém a última posição; só o Stop volta ao início.
    if (step >= 0)
    {
        const int bar = engine.getPlayheadBar();
        lastPlayheadBars = static_cast<float> (bar) + static_cast<float> (step) / static_cast<float> (kNumSteps);
        playlist.setPlayheadBars (lastPlayheadBars);
    }

    std::array<float, kMaxPlaylistTracks> trackLevels {};
    for (int slot = 0; slot < kMaxPlaylistTracks; ++slot)
        trackLevels[static_cast<std::size_t> (slot)] = engine.getTrackMeterLevel (slot);
    playlist.setTrackMeterLevels (trackLevels);

    masterMeterLevel = engine.getMasterMeterLevel();
    if (engine.consumeMasterClipIndicator())
        masterClipIndicatorUntilMs = juce::Time::getMillisecondCounterHiRes() + 1500.0;
    repaint (masterMeterArea);
}

bool MainEditor::keyPressed (const juce::KeyPress& key, juce::Component*)
{
    if (key.getModifiers().isCommandDown() && (key.getKeyCode() == 'Z' || key.getKeyCode() == 'z'))
    {
        if (key.getModifiers().isShiftDown())
            state.getUndoManager().redo();
        else
            state.getUndoManager().undo();

        return true;
    }

    if (key.getModifiers().isCommandDown())
    {
        const int code = juce::CharacterFunctions::toUpperCase (static_cast<juce::juce_wchar> (key.getKeyCode()));

        if (code == 'S') { saveProject (key.getModifiers().isShiftDown()); return true; }
        if (code == 'O') { openProject(); return true; }
        if (code == 'N') { newProject(); return true; }
    }

    if (! key.isKeyCode (juce::KeyPress::spaceKey))
        return false;

    state.setPlaying (! state.isPlaying());
    return true;
}

void MainEditor::refreshFromState()
{
    const bool playing = state.isPlaying();

    // Transporte
    playButton.setToggleState (playing, juce::dontSendNotification);
    playButton.setColour (juce::TextButton::buttonColourId, col (kSurfaceElevated));
    playButton.setColour (juce::TextButton::buttonOnColourId, col (kAccent));
    playButton.setColour (juce::TextButton::textColourOffId, col (kTextPrimary));
    playButton.setColour (juce::TextButton::textColourOnId, col (kBgDeep));
    pauseButton.setColour (juce::TextButton::buttonColourId, col (kSurfaceElevated));
    pauseButton.setColour (juce::TextButton::textColourOffId, col (kTextPrimary));
    stopButton.setColour (juce::TextButton::buttonColourId, col (kSurfaceElevated));
    stopButton.setColour (juce::TextButton::textColourOffId, col (kTextPrimary));
    // Stop fica SEMPRE disponível: depois de Pausar o playhead está parado no meio do projeto e é
    // justamente aí que o usuário precisa do Stop para voltar ao início.
    pauseButton.setEnabled (playing);
    stopButton.setEnabled (true);

    bpmSlider.setValue (state.getBpm(), juce::dontSendNotification);

    // Nome do projeto e indicador de alterações não salvas (•).
    projectLabel.setText ((state.isModified() ? juce::String (juce::CharPointer_UTF8 ("\xE2\x80\xA2 ")) : juce::String())
                              + state.getName(),
                          juce::dontSendNotification);
    saveButton.setColour (juce::TextButton::buttonColourId,
                          state.isModified() ? col (kAccent).withAlpha (0.35f) : col (kSurfaceElevated));

    keyBox.setSelectedId (1 + state.getKeyRoot() + (state.getScale() == Scale::Minor ? 12 : 0),
                          juce::dontSendNotification);

    // A faixa que alimentava a gaveta foi removida (ou o projeto foi recarregado).
    if (detailOpen && state.indexOfTrack (detailTrackId) < 0)
        closeDetailPanel();
}

} // namespace mf

// ===========================================================================
// Projeto (.mfdaw): Novo / Abrir / Salvar
//
// Todo o I/O acontece aqui, na message thread: a audio thread nunca toca em
// arquivo nem no ValueTree. Depois de carregar, o MainProcessor ressincroniza o
// motor sozinho (ele escuta o ProjectState e envia o estado pela fila lock-free).
// ===========================================================================
namespace mf
{
void MainEditor::showProjectError (const juce::String& message)
{
    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                            txt ("Projeto"), message);
}

void MainEditor::confirmDiscardThen (std::function<void()> proceed)
{
    if (! state.isModified())
    {
        proceed();
        return;
    }

    const auto options = juce::MessageBoxOptions()
                             .withIconType (juce::MessageBoxIconType::QuestionIcon)
                             .withTitle (txt ("Alterações não salvas"))
                             .withMessage (txt ("O projeto tem alterações que ainda não foram salvas."))
                             .withButton (txt ("Salvar"))
                             .withButton (txt ("Descartar"))
                             .withButton (txt ("Cancelar"))
                             .withAssociatedComponent (this);

    juce::AlertWindow::showAsync (options, [safe = juce::Component::SafePointer<MainEditor> (this),
                                            proceed = std::move (proceed)] (int result)
    {
        if (safe == nullptr)
            return;

        if (result == 1)
            safe->saveProject (false, proceed);   // só segue se o salvamento der certo
        else if (result == 2)
            proceed();
    });
}

bool MainEditor::writeProjectTo (const juce::File& file)
{
    const auto target = file.withFileExtension (kProjectFileExtension);
    state.setName (target.getFileNameWithoutExtension());

    if (! state.saveToFile (target))
    {
        showProjectError (txt ("Não foi possível salvar o projeto neste local."));
        return false;
    }

    currentFile = target;
    refreshFromState();
    return true;
}

void MainEditor::saveProject (bool forceChooser, std::function<void()> whenSaved)
{
    if (! forceChooser && currentFile != juce::File{})
    {
        if (writeProjectTo (currentFile) && whenSaved)
            whenSaved();
        return;
    }

    const auto start = (currentFile != juce::File{} ? currentFile.getParentDirectory()
                                                    : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory))
                           .getChildFile (state.getName() + kProjectFileExtension);

    fileChooser = std::make_unique<juce::FileChooser> (txt ("Salvar projeto"), start,
                                                       juce::String ("*") + kProjectFileExtension);
    fileChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe = juce::Component::SafePointer<MainEditor> (this),
                               whenSaved = std::move (whenSaved)] (const juce::FileChooser& chooser)
                              {
                                  const auto file = chooser.getResult();
                                  if (safe == nullptr || file == juce::File{})
                                      return;

                                  if (safe->writeProjectTo (file) && whenSaved)
                                      whenSaved();
                              });
}

void MainEditor::newProject()
{
    confirmDiscardThen ([this]
    {
        engine.requestStop();
        state.setPlaying (false);
        state.setRecording (false);
        state.newProject();
        currentFile = juce::File{};
        lastPlayheadBars = 0.0f;
        playlist.setPlayheadBars (0.0f);
        closeDetailPanel();
        refreshFromState();
    });
}

void MainEditor::openProject()
{
    confirmDiscardThen ([this]
    {
        const auto start = currentFile != juce::File{} ? currentFile.getParentDirectory()
                                                       : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
        fileChooser = std::make_unique<juce::FileChooser> (txt ("Abrir projeto"), start,
                                                           juce::String ("*") + kProjectFileExtension);
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe = juce::Component::SafePointer<MainEditor> (this)] (const juce::FileChooser& chooser)
                                  {
                                      const auto file = chooser.getResult();
                                      if (safe == nullptr || file == juce::File{})
                                          return;

                                      auto& self = *safe;
                                      self.engine.requestStop();
                                      self.state.setPlaying (false);
                                      self.state.setRecording (false);

                                      // Arquivo inválido: o projeto atual permanece intacto (ver ProjectFileTests).
                                      if (! self.state.loadFromFile (file))
                                      {
                                          self.showProjectError (txt ("Este arquivo não é um projeto .mfdaw válido."));
                                          return;
                                      }

                                      self.currentFile = file;
                                      self.lastPlayheadBars = 0.0f;
                                      self.playlist.setPlayheadBars (0.0f);
                                      self.closeDetailPanel();
                                      self.refreshFromState();
                                  });
    });
}
} // namespace mf

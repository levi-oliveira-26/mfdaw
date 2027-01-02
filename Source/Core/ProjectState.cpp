#include "Core/ProjectState.h"

#include <algorithm>
#include <cmath>

#include "Core/FaderScale.h"

namespace mf
{
namespace
{
constexpr const char* kDefaultTrackNames[kNumTracks] = {
    "Kick", "Snare", "Hi-Hat", "Perc",
    "Track 05", "Track 06", "Track 07", "Track 08",
    "Track 09", "Track 10", "Track 11", "Track 12",
    "Track 13", "Track 14", "Track 15", "Track 16"
};
constexpr int kCurrentProjectFormatVersion = 1;

[[nodiscard]] bool migrateProject (juce::ValueTree& project)
{
    const auto versionValue = project.getProperty (IDs::formatVersion);
    int version = 0;

    if (versionValue.isInt())
        version = static_cast<int> (versionValue);
    else if (versionValue.isInt64())
    {
        const auto wideVersion = static_cast<juce::int64> (versionValue);
        if (wideVersion < 0 || wideVersion > kCurrentProjectFormatVersion)
            return false;
        version = static_cast<int> (wideVersion);
    }
    else if (! versionValue.isVoid())
    {
        return false;
    }

    if (version < 0 || version > kCurrentProjectFormatVersion)
        return false;

    // Arquivos anteriores ao campo formatVersion são tratados como versão 0;
    // ensureStructure aplica os defaults e compatibilidades já existentes.
    if (version == 0)
    {
        project.setProperty (IDs::formatVersion, 1, nullptr);
        version = 1;
    }

    return version == kCurrentProjectFormatVersion;
}

[[nodiscard]] bool isTrackValid (int track) noexcept { return track >= 0 && track < kNumTracks; }

[[nodiscard]] bool isRecordTrackNode (const juce::ValueTree& trackNode)
{
    return trackNode.isValid()
           && static_cast<int> (trackNode.getProperty (IDs::trackType, -1)) == static_cast<int> (TrackType::Record);
}

/** Faixas cujos clipes tocam áudio de arquivo (takes): Voz e Amostra. */
[[nodiscard]] bool isAudioSourceTrackNode (const juce::ValueTree& trackNode)
{
    if (! trackNode.isValid())
        return false;

    const int type = static_cast<int> (trackNode.getProperty (IDs::trackType, -1));
    return type == static_cast<int> (TrackType::Record) || type == static_cast<int> (TrackType::Sample);
}

[[nodiscard]] int clipStartStep (const juce::ValueTree& node)
{
    return node.hasProperty (IDs::clipStartStep)
               ? static_cast<int> (node.getProperty (IDs::clipStartStep, 0))
               : static_cast<int> (node.getProperty (IDs::startBar, 0)) * kStepsPerBar;
}

[[nodiscard]] int clipLengthSteps (const juce::ValueTree& node)
{
    return node.hasProperty (IDs::clipLengthSteps)
               ? static_cast<int> (node.getProperty (IDs::clipLengthSteps, 0))
               : static_cast<int> (node.getProperty (IDs::lengthBars, 0)) * kStepsPerBar;
}

void setClipStepRange (juce::ValueTree& node, int startStep, int lengthSteps, juce::UndoManager* undo)
{
    const int endStep = startStep + lengthSteps;
    node.setProperty (IDs::clipStartStep, startStep, undo);
    node.setProperty (IDs::clipLengthSteps, lengthSteps, undo);
    node.setProperty (IDs::startBar, startStep / kStepsPerBar, undo);
    node.setProperty (IDs::lengthBars, (endStep + kStepsPerBar - 1) / kStepsPerBar
                                               - startStep / kStepsPerBar, undo);
}

[[nodiscard]] juce::Identifier velocityProperty (int step)
{
    return juce::Identifier ("velocity" + juce::String (step));
}

[[nodiscard]] juce::var valueTreeToJson (const juce::ValueTree& source)
{
    auto* object = new juce::DynamicObject();
    object->setProperty ("type", source.getType().toString());

    auto* propertiesObject = new juce::DynamicObject();
    for (int i = 0; i < source.getNumProperties(); ++i)
    {
        const auto name = source.getPropertyName (i);
        propertiesObject->setProperty (name, source[name]);
    }

    object->setProperty ("properties", juce::var (propertiesObject));

    juce::Array<juce::var> children;
    for (int i = 0; i < source.getNumChildren(); ++i)
        children.add (valueTreeToJson (source.getChild (i)));

    object->setProperty ("children", juce::var (children));
    return juce::var (object);
}

[[nodiscard]] juce::ValueTree valueTreeFromJson (const juce::var& json)
{
    const auto* object = json.getDynamicObject();
    if (object == nullptr)
        return juce::ValueTree();

    const auto type = object->getProperty ("type").toString();
    if (type.isEmpty())
        return juce::ValueTree();

    juce::ValueTree result { juce::Identifier (type) };

    if (const auto* propertiesObject = object->getProperty ("properties").getDynamicObject())
    {
        const auto& properties = propertiesObject->getProperties();
        for (int i = 0; i < properties.size(); ++i)
        {
            const auto name = properties.getName (i);
            result.setProperty (name, properties[name], nullptr);
        }
    }

    if (const auto* children = object->getProperty ("children").getArray())
    {
        for (const auto& childJson : *children)
        {
            auto child = valueTreeFromJson (childJson);
            if (child.isValid())
                result.appendChild (child, nullptr);
        }
    }

    return result;
}
} // namespace

// ---------------------------------------------------------------------------
// Construção
// ---------------------------------------------------------------------------
ProjectState::ProjectState()
    : tree (IDs::project),
      session (IDs::session)
{
    // Padrões inteligentes (Card 0.1): 120 BPM, C Maior, 44.1 kHz, 24 bits.
    ensureStructure();

    // PIVOT: o projeto nasce VAZIO. Nenhum padrão rítmico pré-carregado e a
    // Playlist começa com 0 faixas; o usuário monta o fluxo adicionando faixas.

    session.setProperty (IDs::currentStep, 1, nullptr);
    session.setProperty (IDs::freeMode, false, nullptr);
    session.setProperty (IDs::playing, false, nullptr);
    session.setProperty (IDs::recording, false, nullptr);

    swingAmount.store (juce::jlimit (0.0f, 1.0f,
                                     static_cast<float> (tree.getProperty (IDs::swing, 0.0))),
                       std::memory_order_release);
    masterGain.store (juce::jlimit (0.0f, 1.0f,
                                    static_cast<float> (tree.getProperty (IDs::masterGain, 1.0))),
                      std::memory_order_release);
    masterMuted.store (static_cast<bool> (tree.getProperty (IDs::masterMuted, false)),
                       std::memory_order_release);
    masterSolo.store (static_cast<bool> (tree.getProperty (IDs::masterSolo, false)),
                      std::memory_order_release);
    masterBrightness.store (juce::jlimit (0.0f, 1.0f,
                                          static_cast<float> (tree.getProperty (IDs::masterBrightness, 0.5))),
                            std::memory_order_release);
    masterSpace.store (juce::jlimit (0.0f, 1.0f,
                                     static_cast<float> (tree.getProperty (IDs::masterSpace, 0.0))),
                       std::memory_order_release);
    modified.store (false, std::memory_order_release);

    // Só começamos a escutar depois da montagem inicial (projeto novo = limpo).
    tree.addListener (this);
}

ProjectState::~ProjectState()
{
    tree.removeListener (this);
}

void ProjectState::ensureStructure()
{
    const auto ensure = [this] (const juce::Identifier& id, const juce::var& defaultValue)
    {
        if (! tree.hasProperty (id))
            tree.setProperty (id, defaultValue, nullptr);
    };

    ensure (IDs::name, "Novo Projeto");
    ensure (IDs::bpm, 120);
    ensure (IDs::keyRoot, 0);
    ensure (IDs::scale, 0);
    ensure (IDs::sampleRate, 44100.0);
    ensure (IDs::bitDepth, 24);
    ensure (IDs::formatVersion, kCurrentProjectFormatVersion);
    ensure (IDs::swing, 0.0);
    ensure (IDs::masterGain, 1.0);
    ensure (IDs::masterMuted, false);
    ensure (IDs::masterSolo, false);
    ensure (IDs::masterBrightness, 0.5);
    ensure (IDs::masterSpace, 0.0);

    // Arquivo corrompido / editado à mão: força BPM dentro dos limites.
    const int currentBpm = getBpm();
    const int clampedBpm = juce::jlimit (kMinBpm, kMaxBpm, currentBpm);
    if (clampedBpm != currentBpm)
        tree.setProperty (IDs::bpm, clampedBpm, nullptr);

    tree.getOrCreateChildWithName (IDs::harmony, nullptr);
    tree.getOrCreateChildWithName (IDs::voiceTracks, nullptr);
    sanitizePlaylist();

    auto sequencer = tree.getOrCreateChildWithName (IDs::sequencer, nullptr);

    while (sequencer.getNumChildren() < kNumTracks)
    {
        juce::ValueTree newTrack (IDs::track);
        newTrack.setProperty (IDs::name, kDefaultTrackNames[sequencer.getNumChildren()], nullptr);
        newTrack.setProperty (IDs::mask, 0, nullptr);
        sequencer.appendChild (newTrack, nullptr);
    }

    for (int track = 0; track < kNumTracks; ++track)
    {
        auto trackTree = sequencer.getChild (track);
        if (! trackTree.hasProperty (IDs::name))
            trackTree.setProperty (IDs::name, kDefaultTrackNames[track], nullptr);

        for (int step = 0; step < kNumSteps; ++step)
        {
            if (! trackTree.hasProperty (velocityProperty (step)))
                trackTree.setProperty (velocityProperty (step), 100, nullptr);
        }
    }
}

void ProjectState::sanitizePlaylist()
{
    auto playlist = tree.getOrCreateChildWithName (IDs::playlist, nullptr);

    // 1) Descarta nós inválidos (arquivo editado à mão) e os que excedem o limite.
    for (int i = playlist.getNumChildren(); --i >= 0;)
    {
        const auto child = playlist.getChild (i);
        const bool valid = i < kMaxPlaylistTracks
                        && child.hasType (IDs::playlistTrack)
                        && isValidTrackType (static_cast<int> (child.getProperty (IDs::trackType, -1)));

        if (! valid)
            playlist.removeChild (i, nullptr);
    }

    // 2) Ids únicos e positivos; contador monotônico acima de todos eles.
    int highestId = static_cast<int> (playlist.getProperty (IDs::nextTrackId, 1)) - 1;
    for (int i = 0; i < playlist.getNumChildren(); ++i)
        highestId = juce::jmax (highestId, static_cast<int> (playlist.getChild (i).getProperty (IDs::trackId, 0)));

    juce::Array<int> usedIds;
    for (int i = 0; i < playlist.getNumChildren(); ++i)
    {
        auto child = playlist.getChild (i);
        int id = static_cast<int> (child.getProperty (IDs::trackId, 0));

        if (id <= 0 || usedIds.contains (id))
        {
            id = ++highestId;
            child.setProperty (IDs::trackId, id, nullptr);
        }

        usedIds.add (id);

        if (! child.hasProperty (IDs::gain))
            child.setProperty (IDs::gain, static_cast<double> (fader::kDefaultPosition), nullptr);

        if (! child.hasProperty (IDs::name))
        {
            if (const auto model = TrackModel::create (child, nullptr))
                child.setProperty (IDs::name, model->getBaseName(), nullptr);
        }
    }

    if (static_cast<int> (playlist.getProperty (IDs::nextTrackId, 0)) != highestId + 1)
        playlist.setProperty (IDs::nextTrackId, highestId + 1, nullptr);

    // 3) Clipes: só nós CLIP válidos, dentro do projeto, sem sobreposição e com ids únicos.
    int highestClipId = static_cast<int> (playlist.getProperty (IDs::nextClipId, 1)) - 1;
    for (int t = 0; t < playlist.getNumChildren(); ++t)
    {
        const auto trackNode = playlist.getChild (t);
        for (int c = 0; c < trackNode.getNumChildren(); ++c)
            highestClipId = juce::jmax (highestClipId,
                                        static_cast<int> (trackNode.getChild (c).getProperty (IDs::clipId, 0)));
    }

    juce::Array<int> usedClipIds;
    for (int t = 0; t < playlist.getNumChildren(); ++t)
    {
        auto trackNode = playlist.getChild (t);
        std::vector<ClipData> kept;

        for (int c = 0; c < trackNode.getNumChildren();)
        {
            auto node = trackNode.getChild (c);

            if (node.hasType (IDs::note) || node.hasType (IDs::take))   // validados nos passos 4 e 6
            {
                ++c;
                continue;
            }

            int startStep = 0;
            int lengthSteps = 0;
            bool valid = node.hasType (IDs::clip);
            const int legacyStartBar = static_cast<int> (node.getProperty (IDs::startBar, -1));
            const int legacyLengthBars = static_cast<int> (node.getProperty (IDs::lengthBars, 0));

            if (node.hasProperty (IDs::clipStartStep) && node.hasProperty (IDs::clipLengthSteps))
            {
                startStep = clipStartStep (node);
                lengthSteps = clipLengthSteps (node);
                valid = valid && clip::isValidStepRange (startStep, lengthSteps);
                if (valid)
                {
                    const int expectedStartBar = startStep / kStepsPerBar;
                    const int expectedLengthBars = (startStep + lengthSteps + kStepsPerBar - 1) / kStepsPerBar
                                                   - expectedStartBar;
                    if (legacyStartBar != expectedStartBar || legacyLengthBars != expectedLengthBars)
                    {
                        valid = clip::isValidRange (legacyStartBar, legacyLengthBars);
                        if (valid)
                        {
                            startStep = legacyStartBar * kStepsPerBar;
                            lengthSteps = legacyLengthBars * kStepsPerBar;
                        }
                    }
                }
            }
            else if (clip::isValidRange (legacyStartBar, legacyLengthBars))
            {
                startStep = legacyStartBar * kStepsPerBar;
                lengthSteps = legacyLengthBars * kStepsPerBar;
            }
            else
            {
                valid = false;
            }

            valid = valid && clip::isValidStepRange (startStep, lengthSteps);

            for (const auto& other : kept)
                if (valid && clip::overlapsSteps (startStep, lengthSteps, other.startStep, other.lengthSteps))
                    valid = false;

            if (! valid)
            {
                trackNode.removeChild (c, nullptr);
                continue;
            }

            int id = static_cast<int> (node.getProperty (IDs::clipId, 0));
            if (id <= 0 || usedClipIds.contains (id))
            {
                id = ++highestClipId;
                node.setProperty (IDs::clipId, id, nullptr);
            }

            usedClipIds.add (id);
            const int startBar = startStep / kStepsPerBar;
            const int endBar = (startStep + lengthSteps + kStepsPerBar - 1) / kStepsPerBar;
            kept.push_back ({ id, startBar, endBar - startBar,
                              static_cast<int> (node.getProperty (IDs::takeId, -1)), 0,
                              startStep, lengthSteps });
            ++c;
        }
    }

    if (static_cast<int> (playlist.getProperty (IDs::nextClipId, 0)) != highestClipId + 1)
        playlist.setProperty (IDs::nextClipId, highestClipId + 1, nullptr);

    // 4) Notas: só em faixas de Melodia; passo/altura válidos; sem duplicatas; limite por faixa.
    for (int t = 0; t < playlist.getNumChildren(); ++t)
    {
        auto trackNode = playlist.getChild (t);
        const bool isMelody = static_cast<int> (trackNode.getProperty (IDs::trackType, -1))
                              == static_cast<int> (TrackType::Melody);
        juce::Array<int> seen;

        for (int c = 0; c < trackNode.getNumChildren();)
        {
            auto node = trackNode.getChild (c);
            if (! node.hasType (IDs::note))
            {
                ++c;
                continue;
            }

            const int step  = static_cast<int> (node.getProperty (IDs::noteStep, -1));
            const int pitch = static_cast<int> (node.getProperty (IDs::notePitch, -1));
            const int key   = step * 128 + pitch;

            if (! isMelody || ! melody::isValidNote (step, pitch) || seen.contains (key)
                || seen.size() >= kMaxMelodyNotesPerTrack)
            {
                trackNode.removeChild (c, nullptr);
                continue;
            }

            seen.add (key);
            ++c;
        }
    }

    // 5) Máscara de cartões da Harmonia: só em faixas de Harmonia e dentro dos 4 bits.
    for (int t = 0; t < playlist.getNumChildren(); ++t)
    {
        auto trackNode = playlist.getChild (t);
        if (! trackNode.hasProperty (IDs::chordMask))
            continue;

        if (static_cast<int> (trackNode.getProperty (IDs::trackType, -1)) != static_cast<int> (TrackType::Harmony))
            trackNode.removeProperty (IDs::chordMask, nullptr);
        else
        {
            const int raw = static_cast<int> (trackNode.getProperty (IDs::chordMask, kHarmonyAllCardsMask));
            if ((raw & kHarmonyAllCardsMask) != raw)
                trackNode.setProperty (IDs::chordMask, raw & kHarmonyAllCardsMask, nullptr);
        }
    }

    // 6) Takes de voz: só em faixas de Voz; arquivo, início e duração válidos; ids únicos; limite por faixa.
    int highestTakeId = static_cast<int> (playlist.getProperty (IDs::nextTakeId, 1)) - 1;
    for (int t = 0; t < playlist.getNumChildren(); ++t)
    {
        const auto trackNode = playlist.getChild (t);
        for (int c = 0; c < trackNode.getNumChildren(); ++c)
            highestTakeId = juce::jmax (highestTakeId,
                                        static_cast<int> (trackNode.getChild (c).getProperty (IDs::takeId, 0)));
    }

    juce::Array<int> usedTakeIds;
    for (int t = 0; t < playlist.getNumChildren(); ++t)
    {
        auto trackNode = playlist.getChild (t);
        const bool isRecord = isAudioSourceTrackNode (trackNode);   // Voz ou Amostra
        const bool isSample = static_cast<int> (trackNode.getProperty (IDs::trackType, -1))
                              == static_cast<int> (TrackType::Sample);
        int keptOnTrack = 0;
        juce::Array<int> keptIds;

        for (int c = 0; c < trackNode.getNumChildren();)
        {
            auto node = trackNode.getChild (c);
            if (! node.hasType (IDs::take))
            {
                ++c;
                continue;
            }

            const bool valid = isRecord
                            && node.getProperty (IDs::filePath, "").toString().isNotEmpty()
                            && take::isValidStartStep (static_cast<int> (node.getProperty (IDs::takeStartStep, -1)))
                            && take::isValidDuration (static_cast<double> (node.getProperty (IDs::durationSeconds, 0.0)))
                            && keptOnTrack < kMaxTakesPerTrack;

            if (! valid)
            {
                trackNode.removeChild (c, nullptr);
                continue;
            }

            // Edições só existem em Amostras e sempre dentro dos limites.
            if (isSample)
            {
                const SampleEdit edit { static_cast<bool> (node.getProperty (IDs::trimSilence, false)),
                                        static_cast<bool> (node.getProperty (IDs::normalizeAudio, false)),
                                        static_cast<int> (node.getProperty (IDs::fadeInMs, 0)),
                                        static_cast<int> (node.getProperty (IDs::fadeOutMs, 0)) };
                const auto safe = edit.clamped();
                if (safe.fadeInMs != edit.fadeInMs)   node.setProperty (IDs::fadeInMs, safe.fadeInMs, nullptr);
                if (safe.fadeOutMs != edit.fadeOutMs) node.setProperty (IDs::fadeOutMs, safe.fadeOutMs, nullptr);
            }
            else
            {
                for (const auto* key : { &IDs::trimSilence, &IDs::normalizeAudio, &IDs::fadeInMs, &IDs::fadeOutMs })
                    node.removeProperty (*key, nullptr);
            }

            int id = static_cast<int> (node.getProperty (IDs::takeId, 0));
            if (id <= 0 || usedTakeIds.contains (id))
            {
                id = ++highestTakeId;
                node.setProperty (IDs::takeId, id, nullptr);
            }

            usedTakeIds.add (id);
            keptIds.add (id);
            ++keptOnTrack;
            ++c;
        }

        // Take ativo que não existe mais (ou faixa que não é de Voz): a propriedade sai.
        if (trackNode.hasProperty (IDs::activeTake)
            && ! keptIds.contains (static_cast<int> (trackNode.getProperty (IDs::activeTake, -1))))
            trackNode.removeProperty (IDs::activeTake, nullptr);
    }

    if (static_cast<int> (playlist.getProperty (IDs::nextTakeId, 0)) != highestTakeId + 1)
        playlist.setProperty (IDs::nextTakeId, highestTakeId + 1, nullptr);

    // 7) Vínculos clipe -> take: limpa referências órfãs e migra clipes do Slice 06
    // (sem takeId) para o take ativo/mais recente da faixa de Voz.
    for (int t = 0; t < playlist.getNumChildren(); ++t)
    {
        auto trackNode = playlist.getChild (t);
        const bool isRecord = isAudioSourceTrackNode (trackNode);
        juce::Array<int> validTakeIds;
        int latestTakeId = -1;

        for (int c = 0; c < trackNode.getNumChildren(); ++c)
        {
            const auto child = trackNode.getChild (c);
            if (child.hasType (IDs::take))
            {
                const int id = static_cast<int> (child.getProperty (IDs::takeId, -1));
                validTakeIds.add (id);
                latestTakeId = id;
            }
        }

        int activeId = static_cast<int> (trackNode.getProperty (IDs::activeTake, -1));
        if (! validTakeIds.contains (activeId))
            activeId = latestTakeId;

        for (int c = 0; c < trackNode.getNumChildren(); ++c)
        {
            auto child = trackNode.getChild (c);
            if (! child.hasType (IDs::clip))
                continue;

            if (child.hasProperty (IDs::clipOffsetMs))   // trim esquerdo: só clipes de áudio, nos limites
            {
                const int offset = static_cast<int> (child.getProperty (IDs::clipOffsetMs, 0));
                const int safe = juce::jlimit (0, clip::kMaxClipOffsetMs, offset);
                if (! isRecord || safe == 0)
                    child.removeProperty (IDs::clipOffsetMs, nullptr);
                else if (safe != offset)
                    child.setProperty (IDs::clipOffsetMs, safe, nullptr);
            }

            if (! isRecord)
            {
                if (child.hasProperty (IDs::takeId))
                    child.removeProperty (IDs::takeId, nullptr);
                continue;
            }

            if (! child.hasProperty (IDs::takeId))
            {
                if (activeId > 0)
                    child.setProperty (IDs::takeId, activeId, nullptr);
                continue;
            }

            const int linkedId = static_cast<int> (child.getProperty (IDs::takeId, -1));
            if (! validTakeIds.contains (linkedId))
                child.removeProperty (IDs::takeId, nullptr);
        }
    }
}

int ProjectState::allocateTrackId()
{
    auto playlist = tree.getChildWithName (IDs::playlist);
    int next = static_cast<int> (playlist.getProperty (IDs::nextTrackId, 1));

    for (int i = 0; i < playlist.getNumChildren(); ++i)
        next = juce::jmax (next, static_cast<int> (playlist.getChild (i).getProperty (IDs::trackId, 0)) + 1);

    playlist.setProperty (IDs::nextTrackId, next + 1, nullptr);
    return next;
}

int ProjectState::allocateClipId()
{
    auto playlist = tree.getChildWithName (IDs::playlist);
    int next = static_cast<int> (playlist.getProperty (IDs::nextClipId, 1));

    for (int t = 0; t < playlist.getNumChildren(); ++t)
    {
        const auto trackNode = playlist.getChild (t);
        for (int c = 0; c < trackNode.getNumChildren(); ++c)
            next = juce::jmax (next, static_cast<int> (trackNode.getChild (c).getProperty (IDs::clipId, 0)) + 1);
    }

    playlist.setProperty (IDs::nextClipId, next + 1, nullptr);   // contador não é desfeito: ids nunca voltam
    return next;
}

int ProjectState::allocateTakeId()
{
    auto playlist = tree.getChildWithName (IDs::playlist);
    int next = static_cast<int> (playlist.getProperty (IDs::nextTakeId, 1));

    for (int t = 0; t < playlist.getNumChildren(); ++t)
    {
        const auto trackNode = playlist.getChild (t);
        for (int c = 0; c < trackNode.getNumChildren(); ++c)
            next = juce::jmax (next, static_cast<int> (trackNode.getChild (c).getProperty (IDs::takeId, 0)) + 1);
    }

    playlist.setProperty (IDs::nextTakeId, next + 1, nullptr);   // contador não é desfeito: ids nunca voltam
    return next;
}

juce::ValueTree ProjectState::findTrackNode (int trackId) const
{
    const int index = indexOfTrack (trackId);
    return index < 0 ? juce::ValueTree() : tree.getChildWithName (IDs::playlist).getChild (index);
}

// ---------------------------------------------------------------------------
// Playlist / Arrangement View (Pivot)
// ---------------------------------------------------------------------------
int ProjectState::addTrack (TrackType type)
{
    if (! isValidTrackType (static_cast<int> (type)))
        return -1;

    auto playlist = tree.getChildWithName (IDs::playlist);
    if (! playlist.isValid() || playlist.getNumChildren() >= kMaxPlaylistTracks)
        return -1;

    int sameTypeCount = 0;
    for (int i = 0; i < playlist.getNumChildren(); ++i)
        if (static_cast<int> (playlist.getChild (i).getProperty (IDs::trackType, -1)) == static_cast<int> (type))
            ++sameTypeCount;

    // Nome padrão vem da própria subclasse ("Bateria 1", "Bateria 2", ...).
    const auto probe = TrackModel::create (TrackModel::createNode (type, 0, {}), nullptr);
    if (probe == nullptr)
        return -1;

    const int id = allocateTrackId();
    const auto name = probe->getBaseName() + " " + juce::String (sameTypeCount + 1);

    // O nó já nasce completo (id, tipo, nome, fader) antes de entrar na árvore:
    // quem escuta valueTreeChildAdded enxerga um estado consistente.
    undoManager.beginNewTransaction();
    playlist.appendChild (TrackModel::createNode (type, id, name), &undoManager);
    return id;
}

bool ProjectState::removeTrack (int trackId)
{
    const int index = indexOfTrack (trackId);
    if (index < 0)
        return false;

    undoManager.beginNewTransaction();
    tree.getChildWithName (IDs::playlist).removeChild (index, &undoManager);
    return true;
}

int ProjectState::getNumTracks() const
{
    return tree.getChildWithName (IDs::playlist).getNumChildren();
}

int ProjectState::indexOfTrack (int trackId) const
{
    const auto playlist = tree.getChildWithName (IDs::playlist);

    for (int i = 0; i < playlist.getNumChildren(); ++i)
        if (static_cast<int> (playlist.getChild (i).getProperty (IDs::trackId, -1)) == trackId)
            return i;

    return -1;
}

std::unique_ptr<TrackModel> ProjectState::getTrackByIndex (int index)
{
    const auto playlist = tree.getChildWithName (IDs::playlist);
    if (index < 0 || index >= playlist.getNumChildren())
        return nullptr;

    return TrackModel::create (playlist.getChild (index), &undoManager);
}

bool ProjectState::anyTrackSolo() const
{
    const auto playlist = tree.getChildWithName (IDs::playlist);

    for (int i = 0; i < playlist.getNumChildren(); ++i)
        if (static_cast<bool> (playlist.getChild (i).getProperty (IDs::trackSolo, false)))
            return true;

    return false;
}

std::unique_ptr<TrackModel> ProjectState::getTrackById (int trackId)
{
    return getTrackByIndex (indexOfTrack (trackId));
}

// ---------------------------------------------------------------------------
// Clipes (Vertical Slice 02)
// ---------------------------------------------------------------------------
bool ProjectState::canPlaceClip (int trackId, int startBar, int lengthBars, int ignoreClipId) const
{
    if (! clip::isValidRange (startBar, lengthBars))
        return false;

    return canPlaceClipAtStep (trackId, startBar * kStepsPerBar, lengthBars * kStepsPerBar, ignoreClipId);
}

bool ProjectState::canPlaceClipAtStep (int trackId, int startStep, int lengthSteps, int ignoreClipId) const
{
    const auto trackNode = findTrackNode (trackId);
    if (! trackNode.isValid() || ! clip::isValidStepRange (startStep, lengthSteps))
        return false;

    for (int c = 0; c < trackNode.getNumChildren(); ++c)
    {
        const auto other = trackNode.getChild (c);
        if (! other.hasType (IDs::clip) || static_cast<int> (other.getProperty (IDs::clipId, -1)) == ignoreClipId)
            continue;

        if (clip::overlapsSteps (startStep, lengthSteps, clipStartStep (other), clipLengthSteps (other)))
            return false;
    }

    return true;
}

int ProjectState::addClip (int trackId, int startBar, int lengthBars)
{
    if (! clip::isValidRange (startBar, lengthBars))
        return -1;

    return addClipAtStep (trackId, startBar * kStepsPerBar, lengthBars * kStepsPerBar);
}

int ProjectState::addClipAtStep (int trackId, int startStep, int lengthSteps)
{
    if (! canPlaceClipAtStep (trackId, startStep, lengthSteps))
        return -1;

    auto trackNode = findTrackNode (trackId);
    if (getClips (trackId).size() >= static_cast<std::size_t> (kMaxClipsPerTrack))
        return -1;

    const bool isVoice = isAudioSourceTrackNode (trackNode);   // Voz e Amostra: clipe sempre aponta para um áudio
    const int linkedTakeId = isVoice ? getActiveTakeId (trackId) : -1;

    // Clipes de Voz precisam identificar o áudio que devem reproduzir.
    if (isVoice && linkedTakeId < 0)
        return -1;

    const int id = allocateClipId();

    juce::ValueTree node (IDs::clip);
    node.setProperty (IDs::clipId, id, nullptr);
    setClipStepRange (node, startStep, lengthSteps, nullptr);
    if (isVoice)
        node.setProperty (IDs::takeId, linkedTakeId, nullptr);

    undoManager.beginNewTransaction();
    trackNode.appendChild (node, &undoManager);
    return id;
}

bool ProjectState::removeClip (int trackId, int clipId)
{
    auto trackNode = findTrackNode (trackId);

    for (int c = 0; c < trackNode.getNumChildren(); ++c)
    {
        if (trackNode.getChild (c).hasType (IDs::clip)
            && static_cast<int> (trackNode.getChild (c).getProperty (IDs::clipId, -1)) == clipId)
        {
            undoManager.beginNewTransaction();
            trackNode.removeChild (c, &undoManager);
            return true;
        }
    }

    return false;
}

bool ProjectState::setClipRange (int trackId, int clipId, int startBar, int lengthBars)
{
    auto trackNode = findTrackNode (trackId);

    for (int c = 0; c < trackNode.getNumChildren(); ++c)
    {
        auto node = trackNode.getChild (c);
        if (! node.hasType (IDs::clip) || static_cast<int> (node.getProperty (IDs::clipId, -1)) != clipId)
            continue;

        if (! canPlaceClip (trackId, startBar, lengthBars, clipId))
            return false;

        if (clipStartStep (node) == startBar * kStepsPerBar
            && clipLengthSteps (node) == lengthBars * kStepsPerBar)
            return true;   // nada a fazer (não suja o projeto nem o histórico)

        undoManager.beginNewTransaction();
        setClipStepRange (node, startBar * kStepsPerBar, lengthBars * kStepsPerBar, &undoManager);
        return true;
    }

    return false;
}


juce::ValueTree ProjectState::findClipNode (int trackId, int clipId) const
{
    const auto trackNode = findTrackNode (trackId);
    for (int c = 0; c < trackNode.getNumChildren(); ++c)
    {
        const auto node = trackNode.getChild (c);
        if (node.hasType (IDs::clip) && static_cast<int> (node.getProperty (IDs::clipId, -1)) == clipId)
            return node;
    }

    return {};
}

bool ProjectState::evaluateClipSteps (int trackId, int clipId, int newStartStep, int newEndStep, StepEdit& out) const
{
    const auto node = findClipNode (trackId, clipId);
    if (! node.isValid())
        return false;

    const int oldStart = clipStartStep (node);
    const int newLength = newEndStep - newStartStep;
    const int takeId = static_cast<int> (node.getProperty (IDs::takeId, -1));
    const bool isAudio = takeId >= 0;

    if (! clip::isValidStepRange (newStartStep, newLength))
        return false;
    if (newStartStep == oldStart && newLength == clipLengthSteps (node))
        return false;   // nada a fazer
    if (! isAudio && (newStartStep % kStepsPerBar != 0 || newLength % kStepsPerBar != 0))
        return false;   // clipes de padrão só andam de compasso em compasso
    if (! canPlaceClipAtStep (trackId, newStartStep, newLength, clipId))
        return false;   // não invade o clipe vizinho

    out = { newStartStep, newLength, 0, isAudio };

    if (isAudio)
    {
        out.offsetMs = static_cast<int> (node.getProperty (IDs::clipOffsetMs, 0))
                       + clip::stepsToMs (newStartStep - oldStart, getBpm());
        if (out.offsetMs < 0)
            return false;   // não dá para abrir antes do começo do áudio

        for (const auto& t : getTakes (trackId))
            if (t.id == takeId && out.offsetMs >= static_cast<int> (t.durationSeconds * 1000.0))
                return false;   // cortaria tudo: o clipe ficaria sem som
    }

    return true;
}

bool ProjectState::applyClipSteps (int trackId, int clipId, int newStartStep, int newEndStep)
{
    StepEdit edit;
    if (! evaluateClipSteps (trackId, clipId, newStartStep, newEndStep, edit))
        return false;

    auto node = findClipNode (trackId, clipId);
    undoManager.beginNewTransaction();
    setClipStepRange (node, edit.startStep, edit.lengthSteps, &undoManager);
    if (edit.isAudio)
    {
        if (edit.offsetMs > 0)
            node.setProperty (IDs::clipOffsetMs, edit.offsetMs, &undoManager);
        else
            node.removeProperty (IDs::clipOffsetMs, &undoManager);
    }

    return true;
}

bool ProjectState::canTrimClipStart (int trackId, int clipId, int newStartBar) const
{
    const auto node = findClipNode (trackId, clipId);
    StepEdit unused;
    return node.isValid()
           && evaluateClipSteps (trackId, clipId, newStartBar * kStepsPerBar,
                                 clipStartStep (node) + clipLengthSteps (node), unused);
}

bool ProjectState::trimClipStart (int trackId, int clipId, int newStartBar)
{
    const auto node = findClipNode (trackId, clipId);
    return node.isValid()
           && applyClipSteps (trackId, clipId, newStartBar * kStepsPerBar, clipStartStep (node) + clipLengthSteps (node));
}

bool ProjectState::canTrimClipStartStep (int trackId, int clipId, int newStartStep) const
{
    const auto node = findClipNode (trackId, clipId);
    StepEdit unused;
    return node.isValid()
           && evaluateClipSteps (trackId, clipId, newStartStep, clipStartStep (node) + clipLengthSteps (node), unused);
}

bool ProjectState::trimClipStartStep (int trackId, int clipId, int newStartStep)
{
    const auto node = findClipNode (trackId, clipId);
    return node.isValid()
           && applyClipSteps (trackId, clipId, newStartStep, clipStartStep (node) + clipLengthSteps (node));
}

bool ProjectState::canTrimClipEndStep (int trackId, int clipId, int newEndStep) const
{
    const auto node = findClipNode (trackId, clipId);
    StepEdit unused;
    return node.isValid() && evaluateClipSteps (trackId, clipId, clipStartStep (node), newEndStep, unused);
}

bool ProjectState::trimClipEndStep (int trackId, int clipId, int newEndStep)
{
    const auto node = findClipNode (trackId, clipId);
    return node.isValid() && applyClipSteps (trackId, clipId, clipStartStep (node), newEndStep);
}

bool ProjectState::canMoveClipToStep (int trackId, int clipId, int newStartStep) const
{
    const auto node = findClipNode (trackId, clipId);
    if (! node.isValid() || newStartStep == clipStartStep (node))
        return false;

    const bool isAudio = static_cast<int> (node.getProperty (IDs::takeId, -1)) >= 0;
    return (isAudio || newStartStep % kStepsPerBar == 0)
           && canPlaceClipAtStep (trackId, newStartStep, clipLengthSteps (node), clipId);
}

bool ProjectState::moveClipToStep (int trackId, int clipId, int newStartStep)
{
    if (! canMoveClipToStep (trackId, clipId, newStartStep))
        return false;

    auto node = findClipNode (trackId, clipId);
    undoManager.beginNewTransaction();
    setClipStepRange (node, newStartStep, clipLengthSteps (node), &undoManager);   // o trecho de áudio não muda
    return true;
}

int ProjectState::splitClip (int trackId, int clipId, int atBar)
{
    return splitClipAtStep (trackId, clipId, atBar * kStepsPerBar);
}

int ProjectState::splitClipAtStep (int trackId, int clipId, int atStep)
{
    auto node = findClipNode (trackId, clipId);
    if (! node.isValid())
        return -1;

    const int start = clipStartStep (node);
    const int end = start + clipLengthSteps (node);
    if (atStep <= start || atStep >= end)
        return -1;

    const bool isAudio = static_cast<int> (node.getProperty (IDs::takeId, -1)) >= 0;
    if (! isAudio && atStep % kStepsPerBar != 0)
        return -1;   // clipes de padrão só se dividem na linha de um compasso

    const int newId = allocateClipId();
    juce::ValueTree second (IDs::clip);
    second.setProperty (IDs::clipId, newId, nullptr);
    setClipStepRange (second, atStep, end - atStep, nullptr);
    if (isAudio)
    {
        second.setProperty (IDs::takeId, node.getProperty (IDs::takeId), nullptr);
        // O 2º clipe continua o áudio exatamente de onde o 1º parou.
        const int offset = static_cast<int> (node.getProperty (IDs::clipOffsetMs, 0))
                           + clip::stepsToMs (atStep - start, getBpm());
        if (offset > 0)
            second.setProperty (IDs::clipOffsetMs, juce::jmin (offset, clip::kMaxClipOffsetMs), nullptr);
    }

    undoManager.beginNewTransaction();
    setClipStepRange (node, start, atStep - start, &undoManager);
    findTrackNode (trackId).appendChild (second, &undoManager);
    return newId;
}

bool ProjectState::setClipTake (int trackId, int clipId, int takeId)
{
    auto trackNode = findTrackNode (trackId);
    if (! isAudioSourceTrackNode (trackNode))
        return false;

    if (takeId != -1)
    {
        const auto takes = getTakes (trackId);
        if (std::none_of (takes.begin(), takes.end(),
                          [takeId] (const TakeData& takeData) { return takeData.id == takeId; }))
            return false;
    }

    for (int c = 0; c < trackNode.getNumChildren(); ++c)
    {
        auto node = trackNode.getChild (c);
        if (! node.hasType (IDs::clip)
            || static_cast<int> (node.getProperty (IDs::clipId, -1)) != clipId)
            continue;

        if (static_cast<int> (node.getProperty (IDs::takeId, -1)) == takeId)
            return true;

        undoManager.beginNewTransaction();
        node.setProperty (IDs::takeId, takeId, &undoManager);
        node.removeProperty (IDs::clipOffsetMs, &undoManager);   // o trim era do áudio anterior
        return true;
    }

    return false;
}

std::vector<ClipData> ProjectState::getClips (int trackId) const
{
    std::vector<ClipData> result;
    const auto trackNode = findTrackNode (trackId);

    for (int c = 0; c < trackNode.getNumChildren(); ++c)
    {
        const auto node = trackNode.getChild (c);
        if (node.hasType (IDs::clip))
        {
            const int startStep = clipStartStep (node);
            const int lengthSteps = clipLengthSteps (node);
            const int startBar = startStep / kStepsPerBar;
            const int endBar = (startStep + lengthSteps + kStepsPerBar - 1) / kStepsPerBar;
            result.push_back ({ static_cast<int> (node.getProperty (IDs::clipId, -1)),
                                startBar, endBar - startBar,
                                static_cast<int> (node.getProperty (IDs::takeId, -1)),
                                static_cast<int> (node.getProperty (IDs::clipOffsetMs, 0)),
                                startStep, lengthSteps });
        }
    }

    std::sort (result.begin(), result.end(),
               [] (const ClipData& a, const ClipData& b) { return a.startStep < b.startStep; });
    return result;
}

int ProjectState::getDrumBarMask() const
{
    int mask = 0;
    const auto playlist = tree.getChildWithName (IDs::playlist);

    for (int t = 0; t < playlist.getNumChildren(); ++t)
    {
        const auto trackNode = playlist.getChild (t);
        if (static_cast<int> (trackNode.getProperty (IDs::trackType, -1)) != static_cast<int> (TrackType::Drum))
            continue;

        for (int c = 0; c < trackNode.getNumChildren(); ++c)
        {
            const auto node = trackNode.getChild (c);
            if (node.hasType (IDs::clip))
                mask |= clip::barMaskFor (static_cast<int> (node.getProperty (IDs::startBar, 0)),
                                          static_cast<int> (node.getProperty (IDs::lengthBars, 0)));
        }
    }

    return mask;
}

int ProjectState::getTrackBarMask (int trackId) const
{
    int mask = 0;

    for (const auto& c : getClips (trackId))
        mask |= clip::barMaskFor (c.startBar, c.lengthBars);

    return mask;
}

// ---------------------------------------------------------------------------
// Takes de voz (Vertical Slice 06)
// ---------------------------------------------------------------------------
namespace
{
TakeData readTake (const juce::ValueTree& node)
{
    return { static_cast<int> (node.getProperty (IDs::takeId, -1)),
             node.getProperty (IDs::filePath, "").toString(),
             static_cast<int> (node.getProperty (IDs::takeStartStep, 0)),
             static_cast<double> (node.getProperty (IDs::durationSeconds, 0.0)),
             SampleEdit { static_cast<bool> (node.getProperty (IDs::trimSilence, false)),
                          static_cast<bool> (node.getProperty (IDs::normalizeAudio, false)),
                          static_cast<int> (node.getProperty (IDs::fadeInMs, 0)),
                          static_cast<int> (node.getProperty (IDs::fadeOutMs, 0)) }.clamped() };
}
} // namespace

int ProjectState::addRecordedTake (int trackId, const juce::String& filePath, int startStep, double durationSeconds)
{
    auto trackNode = findTrackNode (trackId);

    if (! isRecordTrackNode (trackNode) || filePath.trim().isEmpty()
        || ! take::isValidStartStep (startStep) || ! take::isValidDuration (durationSeconds)
        || static_cast<int> (getTakes (trackId).size()) >= kMaxTakesPerTrack)
        return -1;

    const int id = allocateTakeId();

    juce::ValueTree node (IDs::take);
    node.setProperty (IDs::takeId, id, nullptr);
    node.setProperty (IDs::filePath, filePath, nullptr);
    node.setProperty (IDs::takeStartStep, startStep, nullptr);
    node.setProperty (IDs::durationSeconds, durationSeconds, nullptr);

    // Clipe que cobre o take, cortado para caber (nunca invade outro clipe; se o compasso
    // inicial já está ocupado não há clipe, mas o take fica salvo).
    const int startBar = take::startBarOf (startStep);
    const int clipBars = juce::jmin (take::barsCovered (startStep, durationSeconds, getBpm()),
                                     getMaxClipLengthAt (trackId, startBar));

    undoManager.beginNewTransaction();   // take + ativo + clipe = UM passo de undo
    trackNode.appendChild (node, &undoManager);
    trackNode.setProperty (IDs::activeTake, id, &undoManager);

    if (clipBars >= kMinClipBars)
    {
        juce::ValueTree clipNode (IDs::clip);
        clipNode.setProperty (IDs::clipId, allocateClipId(), nullptr);
        clipNode.setProperty (IDs::startBar, startBar, nullptr);
        clipNode.setProperty (IDs::lengthBars, clipBars, nullptr);
        clipNode.setProperty (IDs::takeId, id, nullptr);
        trackNode.appendChild (clipNode, &undoManager);
    }

    return id;
}

int ProjectState::addSample (int trackId, const juce::String& filePath, double durationSeconds, int startBar)
{
    auto trackNode = findTrackNode (trackId);
    const bool isSampleTrack = trackNode.isValid()
                               && static_cast<int> (trackNode.getProperty (IDs::trackType, -1)) == static_cast<int> (TrackType::Sample);

    if (! isSampleTrack || filePath.trim().isEmpty() || ! take::isValidDuration (durationSeconds)
        || static_cast<int> (getTakes (trackId).size()) >= kMaxTakesPerTrack
        || startBar >= kPlaylistBars)
        return -1;

    // Compasso do clipe: o pedido, ou o primeiro que tenha espaço livre.
    int clipStart = -1;
    if (startBar >= 0)
        clipStart = getMaxClipLengthAt (trackId, startBar) >= kMinClipBars ? startBar : -1;
    else
        for (int bar = 0; bar < kPlaylistBars && clipStart < 0; ++bar)
            if (getMaxClipLengthAt (trackId, bar) >= kMinClipBars)
                clipStart = bar;

    const int id = allocateTakeId();

    juce::ValueTree node (IDs::take);
    node.setProperty (IDs::takeId, id, nullptr);
    node.setProperty (IDs::filePath, filePath, nullptr);
    node.setProperty (IDs::takeStartStep, juce::jmax (0, clipStart) * kStepsPerBar, nullptr);
    node.setProperty (IDs::durationSeconds, durationSeconds, nullptr);

    undoManager.beginNewTransaction();   // áudio + ativo + clipe = UM passo de undo
    trackNode.appendChild (node, &undoManager);
    trackNode.setProperty (IDs::activeTake, id, &undoManager);

    if (clipStart >= 0)
    {
        const int bars = juce::jmin (take::barsCovered (clipStart * kStepsPerBar, durationSeconds, getBpm()),
                                     getMaxClipLengthAt (trackId, clipStart));
        juce::ValueTree clipNode (IDs::clip);
        clipNode.setProperty (IDs::clipId, allocateClipId(), nullptr);
        clipNode.setProperty (IDs::startBar, clipStart, nullptr);
        clipNode.setProperty (IDs::lengthBars, juce::jmax (kMinClipBars, bars), nullptr);
        clipNode.setProperty (IDs::takeId, id, nullptr);
        trackNode.appendChild (clipNode, &undoManager);
    }

    return id;
}

SampleEdit ProjectState::getSampleEdit (int trackId, int takeId) const
{
    for (const auto& t : getTakes (trackId))
        if (t.id == takeId)
            return t.edit;

    return {};
}

bool ProjectState::setSampleEdit (int trackId, int takeId, const SampleEdit& wanted)
{
    auto trackNode = findTrackNode (trackId);
    if (! trackNode.isValid()
        || static_cast<int> (trackNode.getProperty (IDs::trackType, -1)) != static_cast<int> (TrackType::Sample))
        return false;

    const auto edit = wanted.clamped();

    for (int c = 0; c < trackNode.getNumChildren(); ++c)
    {
        auto node = trackNode.getChild (c);
        if (! node.hasType (IDs::take) || static_cast<int> (node.getProperty (IDs::takeId, -1)) != takeId)
            continue;

        if (readTake (node).edit == edit)
            return true;   // nada mudou: sem histórico

        undoManager.beginNewTransaction();
        node.setProperty (IDs::trimSilence, edit.trimSilence, &undoManager);
        node.setProperty (IDs::normalizeAudio, edit.normalize, &undoManager);
        node.setProperty (IDs::fadeInMs, edit.fadeInMs, &undoManager);
        node.setProperty (IDs::fadeOutMs, edit.fadeOutMs, &undoManager);
        return true;
    }

    return false;
}

std::vector<TakeData> ProjectState::getTakes (int trackId) const
{
    std::vector<TakeData> result;
    const auto trackNode = findTrackNode (trackId);

    for (int c = 0; c < trackNode.getNumChildren(); ++c)
        if (trackNode.getChild (c).hasType (IDs::take))
            result.push_back (readTake (trackNode.getChild (c)));

    return result;   // a ordem dos filhos é a ordem de gravação
}

int ProjectState::getActiveTakeId (int trackId) const
{
    const auto takes = getTakes (trackId);
    if (takes.empty())
        return -1;

    const int wanted = static_cast<int> (findTrackNode (trackId).getProperty (IDs::activeTake, -1));
    for (const auto& t : takes)
        if (t.id == wanted)
            return wanted;

    return takes.back().id;   // sem ativo válido: o mais recente
}

bool ProjectState::setActiveTake (int trackId, int takeId)
{
    auto trackNode = findTrackNode (trackId);
    if (! isAudioSourceTrackNode (trackNode))
        return false;

    for (const auto& t : getTakes (trackId))
    {
        if (t.id != takeId)
            continue;

        if (static_cast<int> (trackNode.getProperty (IDs::activeTake, -1)) != takeId)
        {
            undoManager.beginNewTransaction();
            trackNode.setProperty (IDs::activeTake, takeId, &undoManager);
        }

        return true;
    }

    return false;
}

bool ProjectState::removeTake (int trackId, int takeId)
{
    auto trackNode = findTrackNode (trackId);
    if (! isAudioSourceTrackNode (trackNode))
        return false;

    for (int c = 0; c < trackNode.getNumChildren(); ++c)
    {
        const auto node = trackNode.getChild (c);
        if (! node.hasType (IDs::take) || static_cast<int> (node.getProperty (IDs::takeId, -1)) != takeId)
            continue;

        const bool wasActive = getActiveTakeId (trackId) == takeId;

        undoManager.beginNewTransaction();

        // Apaga primeiro todos os clipes vinculados; take + clipes + ativo são
        // uma única operação de undo/redo.
        for (int i = trackNode.getNumChildren(); --i >= 0;)
        {
            const auto clipNode = trackNode.getChild (i);
            if (clipNode.hasType (IDs::clip)
                && static_cast<int> (clipNode.getProperty (IDs::takeId, -1)) == takeId)
                trackNode.removeChild (i, &undoManager);
        }

        // Reencontrar o take porque a remoção de clipes pode mudar os índices.
        for (int i = 0; i < trackNode.getNumChildren(); ++i)
        {
            const auto takeNode = trackNode.getChild (i);
            if (takeNode.hasType (IDs::take)
                && static_cast<int> (takeNode.getProperty (IDs::takeId, -1)) == takeId)
            {
                trackNode.removeChild (i, &undoManager);
                break;
            }
        }

        if (wasActive)
        {
            const auto remaining = getTakes (trackId);
            if (remaining.empty())
                trackNode.removeProperty (IDs::activeTake, &undoManager);
            else
                trackNode.setProperty (IDs::activeTake, remaining.back().id, &undoManager);
        }

        return true;
    }

    return false;
}

// ---------------------------------------------------------------------------
// Harmonia por faixa (Vertical Slice 05)
// ---------------------------------------------------------------------------
int ProjectState::getHarmonyArmedMask (int trackId) const
{
    const auto trackNode = findTrackNode (trackId);

    if (! trackNode.isValid()
        || static_cast<int> (trackNode.getProperty (IDs::trackType, -1)) != static_cast<int> (TrackType::Harmony))
        return 0;

    return static_cast<int> (trackNode.getProperty (IDs::chordMask, kHarmonyAllCardsMask)) & kHarmonyAllCardsMask;
}

bool ProjectState::setHarmonyCardArmed (int trackId, int card, bool armed)
{
    auto trackNode = findTrackNode (trackId);

    if (! trackNode.isValid() || ! harmony::isValidCard (card)
        || static_cast<int> (trackNode.getProperty (IDs::trackType, -1)) != static_cast<int> (TrackType::Harmony))
        return false;

    const int current = getHarmonyArmedMask (trackId);
    const int updated = armed ? (current | (1 << card)) : (current & ~(1 << card));

    if (updated != current)
    {
        undoManager.beginNewTransaction();
        trackNode.setProperty (IDs::chordMask, updated, &undoManager);
    }

    return true;
}

// ---------------------------------------------------------------------------
// Notas de Melodia (Vertical Slice 04)
// ---------------------------------------------------------------------------
namespace
{
int indexOfNote (const juce::ValueTree& trackNode, int step, int pitch)
{
    for (int c = 0; c < trackNode.getNumChildren(); ++c)
    {
        const auto node = trackNode.getChild (c);
        if (node.hasType (IDs::note)
            && static_cast<int> (node.getProperty (IDs::noteStep, -1)) == step
            && static_cast<int> (node.getProperty (IDs::notePitch, -1)) == pitch)
            return c;
    }

    return -1;
}

int countNotes (const juce::ValueTree& trackNode)
{
    int count = 0;
    for (int c = 0; c < trackNode.getNumChildren(); ++c)
        if (trackNode.getChild (c).hasType (IDs::note))
            ++count;

    return count;
}
} // namespace

bool ProjectState::setMelodyNote (int trackId, int step, int pitch, bool on)
{
    auto trackNode = findTrackNode (trackId);

    if (! trackNode.isValid()
        || static_cast<int> (trackNode.getProperty (IDs::trackType, -1)) != static_cast<int> (TrackType::Melody)
        || ! melody::isValidNote (step, pitch))
        return false;

    const int existing = indexOfNote (trackNode, step, pitch);

    if (on)
    {
        if (existing >= 0)
            return true;

        if (countNotes (trackNode) >= kMaxMelodyNotesPerTrack)
            return false;

        juce::ValueTree node (IDs::note);
        node.setProperty (IDs::noteStep, step, nullptr);
        node.setProperty (IDs::notePitch, pitch, nullptr);
        trackNode.appendChild (node, &undoManager);
        return true;
    }

    if (existing >= 0)
        trackNode.removeChild (existing, &undoManager);

    return true;
}

bool ProjectState::hasMelodyNote (int trackId, int step, int pitch) const
{
    return indexOfNote (findTrackNode (trackId), step, pitch) >= 0;
}

std::vector<MelodyNote> ProjectState::getMelodyNotes (int trackId) const
{
    std::vector<MelodyNote> result;
    const auto trackNode = findTrackNode (trackId);

    for (int c = 0; c < trackNode.getNumChildren(); ++c)
    {
        const auto node = trackNode.getChild (c);
        if (node.hasType (IDs::note))
            result.push_back ({ static_cast<int> (node.getProperty (IDs::noteStep, 0)),
                                static_cast<int> (node.getProperty (IDs::notePitch, 60)) });
    }

    std::sort (result.begin(), result.end(), [] (const MelodyNote& a, const MelodyNote& b)
               { return a.step != b.step ? a.step < b.step : a.pitch < b.pitch; });
    return result;
}

int ProjectState::getMaxClipLengthAt (int trackId, int startBar, int ignoreClipId) const
{
    if (! findTrackNode (trackId).isValid() || startBar < 0 || startBar >= kPlaylistBars)
        return 0;

    int limit = kPlaylistBars - startBar;

    for (const auto& other : getClips (trackId))
    {
        if (other.id == ignoreClipId)
            continue;

        if (other.startBar <= startBar && startBar < other.endBar())
            return 0;

        if (other.startBar > startBar)
            limit = juce::jmin (limit, other.startBar - startBar);
    }

    return limit;
}

// ---------------------------------------------------------------------------
// Projeto — leitura
// ---------------------------------------------------------------------------
juce::String ProjectState::getName() const   { return tree.getProperty (IDs::name, "Novo Projeto").toString(); }
int ProjectState::getBpm() const             { return static_cast<int> (tree.getProperty (IDs::bpm, 120)); }
int ProjectState::getKeyRoot() const         { return static_cast<int> (tree.getProperty (IDs::keyRoot, 0)); }
double ProjectState::getSampleRate() const   { return static_cast<double> (tree.getProperty (IDs::sampleRate, 44100.0)); }
int ProjectState::getBitDepth() const        { return static_cast<int> (tree.getProperty (IDs::bitDepth, 24)); }

Scale ProjectState::getScale() const
{
    return static_cast<int> (tree.getProperty (IDs::scale, 0)) == 1 ? Scale::Minor : Scale::Major;
}

// ---------------------------------------------------------------------------
// Projeto — escrita (todas as mudanças passam pelo UndoManager)
// ---------------------------------------------------------------------------
void ProjectState::setName (const juce::String& newName)
{
    tree.setProperty (IDs::name, newName, &undoManager);
}

void ProjectState::setBpm (int newBpm)
{
    tree.setProperty (IDs::bpm, juce::jlimit (kMinBpm, kMaxBpm, newBpm), &undoManager);
}

void ProjectState::setKey (int root, Scale newScale)
{
    tree.setProperty (IDs::keyRoot, juce::jlimit (0, 11, root), &undoManager);
    tree.setProperty (IDs::scale, newScale == Scale::Minor ? 1 : 0, &undoManager);
}

void ProjectState::setSampleRate (double newRate)
{
    if (newRate > 0.0)
        tree.setProperty (IDs::sampleRate, newRate, &undoManager);
}

void ProjectState::setHarmonyChord (int slot, const std::array<int, 3>& midiNotes)
{
    if (slot < 0 || slot >= 4)
        return;

    auto harmony = tree.getChildWithName (IDs::harmony);
    juce::ValueTree chordTree;

    for (int i = 0; i < harmony.getNumChildren(); ++i)
    {
        auto child = harmony.getChild (i);
        if (static_cast<int> (child.getProperty (IDs::slot, -1)) == slot)
        {
            chordTree = child;
            break;
        }
    }

    juce::String noteList;
    for (size_t i = 0; i < midiNotes.size(); ++i)
    {
        if (i != 0)
            noteList += ",";
        noteList += juce::String (juce::jlimit (0, 127, midiNotes[i]));
    }

    if (chordTree.isValid())
    {
        chordTree.setProperty (IDs::notes, noteList, &undoManager);
    }
    else
    {
        chordTree = juce::ValueTree (IDs::chord);
        chordTree.setProperty (IDs::slot, slot, &undoManager);
        chordTree.setProperty (IDs::notes, noteList, &undoManager);
        harmony.appendChild (chordTree, &undoManager);
    }
}

void ProjectState::addAudioClip (const AudioClipModel& clip)
{
    if (clip.filePath.isEmpty() || ! take::isValidDuration (clip.durationSeconds))
        return;

    const int startPosition = clip.startPosition >= 0
                                  ? clip.startPosition
                                  : juce::jmax (0, clip.startBar) * kStepsPerBar;
    const int durationSteps = clip.duration > 0
                                  ? clip.duration
                                  : juce::jmax (1, static_cast<int> (std::ceil (clip.durationSeconds
                                                                                 * getBpm() / 15.0)));
    const int sourceDurationMs = static_cast<int> (std::ceil (clip.durationSeconds * 1000.0));
    const int trimStart = juce::jlimit (0, sourceDurationMs, clip.trimStartOffset);
    const int trimEnd = juce::jlimit (0, sourceDurationMs, clip.trimEndOffset);
    if (trimStart + trimEnd >= sourceDurationMs)
        return;

    juce::ValueTree clipTree (IDs::audioClip);
    clipTree.setProperty (IDs::filePath, clip.filePath, &undoManager);
    clipTree.setProperty (IDs::startBar, startPosition / kStepsPerBar, &undoManager);
    clipTree.setProperty (IDs::startPosition, startPosition, &undoManager);
    clipTree.setProperty (IDs::duration, durationSteps, &undoManager);
    clipTree.setProperty (IDs::durationSeconds, juce::jmax (0.0, clip.durationSeconds), &undoManager);
    clipTree.setProperty (IDs::trimStartOffset, trimStart, &undoManager);
    clipTree.setProperty (IDs::trimEndOffset, trimEnd, &undoManager);
    tree.getChildWithName (IDs::voiceTracks).appendChild (clipTree, &undoManager);
}

int ProjectState::getNumAudioClips() const
{
    return tree.getChildWithName (IDs::voiceTracks).getNumChildren();
}

AudioClipModel ProjectState::getAudioClip (int index) const
{
    const auto clips = tree.getChildWithName (IDs::voiceTracks);
    if (index < 0 || index >= clips.getNumChildren())
        return {};

    const auto clip = clips.getChild (index);
    const auto durationSeconds = static_cast<double> (clip.getProperty (IDs::durationSeconds, 0.0));
    const int startPosition = static_cast<int> (clip.getProperty (
        IDs::startPosition, static_cast<int> (clip.getProperty (IDs::startBar, 0)) * kStepsPerBar));
    const int duration = static_cast<int> (clip.getProperty (
        IDs::duration, juce::jmax (1, static_cast<int> (std::ceil (durationSeconds * getBpm() / 15.0)))));
    return { clip.getProperty (IDs::filePath, {}).toString(),
             startPosition / kStepsPerBar,
             durationSeconds,
             startPosition,
             duration,
             static_cast<int> (clip.getProperty (IDs::trimStartOffset, 0)),
             static_cast<int> (clip.getProperty (IDs::trimEndOffset, 0)) };
}

juce::String ProjectState::getHarmonyNotes (int slot) const
{
    const auto harmony = tree.getChildWithName (IDs::harmony);
    for (int i = 0; i < harmony.getNumChildren(); ++i)
    {
        const auto chordTree = harmony.getChild (i);
        if (static_cast<int> (chordTree.getProperty (IDs::slot, -1)) == slot)
            return chordTree.getProperty (IDs::notes, "").toString();
    }
    return {};
}

void ProjectState::setSwingAmount (float newAmount)
{
    const float limitedAmount = juce::jlimit (0.0f, 1.0f, newAmount);
    swingAmount.store (limitedAmount, std::memory_order_release);
    tree.setProperty (IDs::swing, limitedAmount, &undoManager);
}

void ProjectState::setMasterGain (float gain)
{
    const float limitedGain = juce::jlimit (0.0f, 1.0f, gain);
    masterGain.store (limitedGain, std::memory_order_release);
    tree.setProperty (IDs::masterGain, limitedGain, &undoManager);
}

void ProjectState::setMasterMuted (bool muted)
{
    masterMuted.store (muted, std::memory_order_release);
    tree.setProperty (IDs::masterMuted, muted, &undoManager);
}

void ProjectState::setMasterSolo (bool solo)
{
    masterSolo.store (solo, std::memory_order_release);
    tree.setProperty (IDs::masterSolo, solo, &undoManager);
}

void ProjectState::setMasterBrightness (float brightness)
{
    const float limitedBrightness = juce::jlimit (0.0f, 1.0f, brightness);
    masterBrightness.store (limitedBrightness, std::memory_order_release);
    tree.setProperty (IDs::masterBrightness, limitedBrightness, &undoManager);
}

void ProjectState::setMasterSpace (float space)
{
    const float limitedSpace = juce::jlimit (0.0f, 1.0f, space);
    masterSpace.store (limitedSpace, std::memory_order_release);
    tree.setProperty (IDs::masterSpace, limitedSpace, &undoManager);
}

// ---------------------------------------------------------------------------
// Step sequencer
// ---------------------------------------------------------------------------
juce::String ProjectState::getTrackName (int track) const
{
    if (! isTrackValid (track))
        return {};

    return tree.getChildWithName (IDs::sequencer).getChild (track).getProperty (IDs::name, "").toString();
}

void ProjectState::setTrackName (int track, const juce::String& newName)
{
    if (! isTrackValid (track))
        return;

    const auto trimmedName = newName.trim();
    if (trimmedName.isEmpty())
        return;

    auto trackTree = tree.getChildWithName (IDs::sequencer).getChild (track);
    trackTree.setProperty (IDs::name, trimmedName, &undoManager);
}

juce::String ProjectState::getDrumSamplePath (int track) const
{
    if (! isTrackValid (track))
        return {};

    return tree.getChildWithName (IDs::sequencer).getChild (track).getProperty (IDs::samplePath, "").toString();
}

void ProjectState::setDrumSamplePath (int track, const juce::String& absolutePath)
{
    if (! isTrackValid (track) || getDrumSamplePath (track) == absolutePath)
        return;

    auto trackTree = tree.getChildWithName (IDs::sequencer).getChild (track);
    undoManager.beginNewTransaction();

    if (absolutePath.isEmpty())
        trackTree.removeProperty (IDs::samplePath, &undoManager);
    else
        trackTree.setProperty (IDs::samplePath, absolutePath, &undoManager);
}

int ProjectState::getTrackMask (int track) const
{
    if (! isTrackValid (track))
        return 0;

    // Sempre lido da árvore viva (sem cache) para nunca devolver dados obsoletos
    // quando um projeto é recarregado.
    return static_cast<int> (tree.getChildWithName (IDs::sequencer).getChild (track).getProperty (IDs::mask, 0));
}

bool ProjectState::isStepActive (int track, int step) const
{
    if (step < 0 || step >= kNumSteps)
        return false;

    return ((getTrackMask (track) >> step) & 1) != 0;
}

void ProjectState::toggleStep (int track, int step)
{
    if (! isTrackValid (track) || step < 0 || step >= kNumSteps)
        return;

    auto trackTree = tree.getChildWithName (IDs::sequencer).getChild (track);
    trackTree.setProperty (IDs::mask, getTrackMask (track) ^ (1 << step), &undoManager);
}

int ProjectState::getStepVelocity (int track, int step) const
{
    if (! isTrackValid (track) || step < 0 || step >= kNumSteps)
        return 100;

    const auto trackTree = tree.getChildWithName (IDs::sequencer).getChild (track);
    return juce::jlimit (0, 127, static_cast<int> (trackTree.getProperty (velocityProperty (step), 100)));
}

void ProjectState::setStepVelocity (int track, int step, int velocity)
{
    if (! isTrackValid (track) || step < 0 || step >= kNumSteps)
        return;

    auto trackTree = tree.getChildWithName (IDs::sequencer).getChild (track);
    trackTree.setProperty (velocityProperty (step), juce::jlimit (0, 127, velocity), &undoManager);
}

// ---------------------------------------------------------------------------
// Sessão (transitória: nunca suja o projeto, nunca entra no undo)
// ---------------------------------------------------------------------------
int ProjectState::getCurrentStep() const
{
    return juce::jlimit (1, kNumWizardSteps, static_cast<int> (session.getProperty (IDs::currentStep, 1)));
}

void ProjectState::setCurrentStep (int step)
{
    session.setProperty (IDs::currentStep, juce::jlimit (1, kNumWizardSteps, step), nullptr);
}

bool ProjectState::isFreeMode() const { return static_cast<bool> (session.getProperty (IDs::freeMode, false)); }
void ProjectState::setFreeMode (bool free) { session.setProperty (IDs::freeMode, free, nullptr); }

bool ProjectState::isPlaying() const { return static_cast<bool> (session.getProperty (IDs::playing, false)); }
void ProjectState::setPlaying (bool shouldPlay) { session.setProperty (IDs::playing, shouldPlay, nullptr); }
bool ProjectState::isRecording() const noexcept
{
    return static_cast<bool> (session.getProperty (IDs::recording, false));
}
void ProjectState::setRecording (bool shouldRecord)
{
    session.setProperty (IDs::recording, shouldRecord, nullptr);
}

// ---------------------------------------------------------------------------
// Persistência (Card 0.2)
// ---------------------------------------------------------------------------
juce::var ProjectState::createJson() const
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    return valueTreeToJson (tree);
}

juce::String ProjectState::createJsonString() const
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    return juce::JSON::toString (createJson(), true);
}

bool ProjectState::loadFromJson (const juce::var& json)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    auto loaded = valueTreeFromJson (json);

    if (! loaded.isValid() || loaded.getType() != IDs::project)
        return false;

    if (! migrateProject (loaded))
        return false;

    // Mantém a raiz existente para não perder os listeners de UI, engine e undo.
    tree.copyPropertiesAndChildrenFrom (loaded, nullptr);
    ensureStructure();
    swingAmount.store (juce::jlimit (0.0f, 1.0f,
                                     static_cast<float> (tree.getProperty (IDs::swing, 0.0))),
                       std::memory_order_release);

    undoManager.clearUndoHistory();
    markSaved();
    return true;
}

bool ProjectState::loadFromJsonString (const juce::String& json)
{
    const auto parsed = juce::JSON::parse (json);
    return parsed.isVoid() ? false : loadFromJson (parsed);
}

void ProjectState::newProject()
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());
    const ProjectState fresh;
    [[maybe_unused]] const bool ok = loadFromJson (fresh.createJson());
    jassert (ok);
}

bool ProjectState::saveToFile (const juce::File& file)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());

    auto projectFile = file;
    projectFile = projectFile.withFileExtension (juce::String (kProjectFileExtension));

    const auto parentDirectory = projectFile.getParentDirectory();
    if (! parentDirectory.isDirectory() && ! parentDirectory.createDirectory())
        return false;

    if (! projectFile.replaceWithText (createJsonString(), false, false))
        return false;

    markSaved();
    return true;
}

bool ProjectState::loadFromFile (const juce::File& file)
{
    jassert (juce::MessageManager::getInstance()->isThisTheMessageThread());

    if (file.getFileExtension().compareIgnoreCase (kProjectFileExtension) != 0)
        return false;

    const auto text = file.loadFileAsString();
    if (! text.isEmpty())
        return loadFromJsonString (text);

    return false;
}

// ---------------------------------------------------------------------------
// Estado "sujo" (isModified)
// ---------------------------------------------------------------------------
void ProjectState::valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier& property)
{
    if (property == IDs::swing)
        swingAmount.store (juce::jlimit (0.0f, 1.0f,
                                         static_cast<float> (tree.getProperty (IDs::swing, 0.0))),
                           std::memory_order_release);
    else if (property == IDs::masterGain)
        masterGain.store (juce::jlimit (0.0f, 1.0f,
                                        static_cast<float> (tree.getProperty (IDs::masterGain, 1.0))),
                          std::memory_order_release);
    else if (property == IDs::masterMuted)
        masterMuted.store (static_cast<bool> (tree.getProperty (IDs::masterMuted, false)),
                           std::memory_order_release);
    else if (property == IDs::masterSolo)
        masterSolo.store (static_cast<bool> (tree.getProperty (IDs::masterSolo, false)),
                          std::memory_order_release);
    else if (property == IDs::masterBrightness)
        masterBrightness.store (juce::jlimit (0.0f, 1.0f,
                                              static_cast<float> (tree.getProperty (IDs::masterBrightness, 0.5))),
                                std::memory_order_release);
    else if (property == IDs::masterSpace)
        masterSpace.store (juce::jlimit (0.0f, 1.0f,
                                         static_cast<float> (tree.getProperty (IDs::masterSpace, 0.0))),
                           std::memory_order_release);

    modified.store (true, std::memory_order_release);
}

void ProjectState::valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&)
{
    modified.store (true, std::memory_order_release);
}

void ProjectState::valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int)
{
    modified.store (true, std::memory_order_release);
}

} // namespace mf

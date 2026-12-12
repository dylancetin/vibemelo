// Project serialisation: one self-contained binary blob holding the document, its audio (losslessly
// compressed), the analysis and the editing state. Used for .vibemelo files and for the plugin state.
#pragma once
#include "EngineTypes.h"
#include "Session.h"
#include <juce_data_structures/juce_data_structures.h>
#include <mutex>

namespace vm
{
/** Editing and playback state saved next to the document. */
struct ProjectSettings
{
    TrackId activeTrack = 0;
    std::set<NoteId> selection;
    SnapSettings snap;
    float masterGainDb = 0.0f;
    bool cycleEnabled = false;
    double cycleStart = 0.0;
    double cycleEnd = 0.0;
    double position = 0.0; // playhead, seconds
    juce::ValueTree uiState { "UI" };
};

struct ProjectData
{
    ProjectState state;
    ProjectSettings settings;
};

/**
    Remembers the compressed form of audio that was already written, keyed by the AudioData object. Audio is
    immutable, so saving a project again (hosts ask for the plugin state often) does not compress it again.
    Thread-safe.
*/
class AudioBlobCache
{
public:
    struct Blob
    {
        int encoding = 0;
        juce::MemoryBlock data;
    };
    std::shared_ptr<const Blob> find (const std::shared_ptr<const AudioData>&);
    void store (const std::shared_ptr<const AudioData>&, std::shared_ptr<const Blob>);

private:
    std::mutex mutex;
    std::vector<std::pair<std::weak_ptr<const AudioData>, std::shared_ptr<const Blob>>> entries;
};

/**
    File layout (all integers little-endian):
        "VIBEMELO"  8 bytes
        int32       format version (currentProjectVersion)
        chunks      { char id[4]; int64 size; byte payload[size]; } until the end

    Readers skip chunks they do not know, and records inside chunks carry their own size so that fields can be
    appended in later versions. A file with a higher format version than this build understands is refused.

    Audio is stored as FLAC when that reproduces the samples bit-exactly (audio that came from 16 / 24 bit
    files), otherwise as byte-shuffled, deflated 32 bit float. Either way loading gives back identical samples.
*/
constexpr int currentProjectVersion = 1;

/** Blocking. Any thread, given data that no other thread changes meanwhile. */
void writeProject (const ProjectData&, juce::MemoryBlock& dest, AudioBlobCache* cache = nullptr);
juce::Result readProject (const void* data, std::size_t size, ProjectData& dest);

juce::Result saveProjectFile (const juce::File&, const ProjectData&, AudioBlobCache* cache = nullptr);
juce::Result loadProjectFile (const juce::File&, ProjectData& dest);

/** True if the data starts with the project magic. */
bool looksLikeProject (const void* data, std::size_t size);
} // namespace vm

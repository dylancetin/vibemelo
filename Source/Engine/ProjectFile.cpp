#include "ProjectFile.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <cstring>
#include <unordered_map>

namespace vm
{
namespace
{
const char projectMagic[8] = { 'V', 'I', 'B', 'E', 'M', 'E', 'L', 'O' };
enum AudioEncoding { encodingPackedFloat = 0, encodingFlac = 1 };

// ---- writing helpers ----------------------------------------------------------------------------

void putString (juce::OutputStream& out, const juce::String& s)
{
    const auto bytes = s.getNumBytesAsUTF8();
    out.writeInt (int (bytes));
    out.write (s.toRawUTF8(), bytes);
}
void putString (juce::OutputStream& out, const std::string& s)
{
    out.writeInt (int (s.size()));
    out.write (s.data(), s.size());
}
void putBlock (juce::OutputStream& out, const void* data, std::size_t size)
{
    out.writeInt64 (juce::int64 (size));
    out.write (data, size);
}
/** A record: its size, then its fields. Readers stop at the size, so fields can be appended later. */
template <typename Fn>
void putRecord (juce::OutputStream& out, Fn&& fill)
{
    juce::MemoryOutputStream rec;
    fill (rec);
    putBlock (out, rec.getData(), rec.getDataSize());
}
template <typename Fn>
void putChunk (juce::OutputStream& out, const char* id, Fn&& fill)
{
    out.write (id, 4);
    putRecord (out, fill);
}

/** Lossless packing of floats: bytes regrouped by significance (which deflate likes much better), then deflate. */
void packFloats (const float* data, std::size_t num, juce::MemoryBlock& dest)
{
    juce::HeapBlock<char> shuffled (num * 4 + 1);
    const auto* src = reinterpret_cast<const char*> (data);
    for (std::size_t b = 0; b < 4; ++b)
    {
        char* d = shuffled.get() + b * num;
        for (std::size_t i = 0; i < num; ++i) d[i] = src[i * 4 + b];
    }
    juce::MemoryOutputStream out (dest, false);
    {
        juce::GZIPCompressorOutputStream gz (out, 3);
        gz.write (shuffled.get(), num * 4);
    }
    out.flush();
}

bool unpackFloats (const void* data, std::size_t size, float* dest, std::size_t num)
{
    juce::MemoryInputStream in (data, size, false);
    juce::GZIPDecompressorInputStream gz (in);
    juce::HeapBlock<char> shuffled (num * 4 + 1);
    std::size_t got = 0;
    while (got < num * 4)
    {
        const int n = gz.read (shuffled.get() + got, int (std::min<std::size_t> (num * 4 - got, 1u << 24)));
        if (n <= 0) return false;
        got += std::size_t (n);
    }
    auto* out = reinterpret_cast<char*> (dest);
    for (std::size_t b = 0; b < 4; ++b)
    {
        const char* s = shuffled.get() + b * num;
        for (std::size_t i = 0; i < num; ++i) out[i * 4 + b] = s[i];
    }
    return true;
}

void putPackedFloats (juce::OutputStream& out, const std::vector<float>& v)
{
    juce::MemoryBlock packed;
    packFloats (v.data(), v.size(), packed);
    out.writeInt64 (juce::int64 (v.size()));
    putBlock (out, packed.getData(), packed.getSize());
}

// FLAC cannot hold every sample rate; the real rate is stored next to the data.
constexpr double flacNominalRate = 48000.0;

std::unique_ptr<juce::AudioFormatReader> openFlac (const void* data, std::size_t size)
{
    juce::FlacAudioFormat flac;
    return std::unique_ptr<juce::AudioFormatReader> (flac.createReaderFor (new juce::MemoryInputStream (data, size, false), true));
}

/** Encodes as 24 bit FLAC and checks that decoding gives back exactly the same floats. */
bool encodeFlacExact (const AudioData& audio, juce::MemoryBlock& dest)
{
    const auto channels = audio.numChannels();
    const auto frames = audio.numFrames();
    if (channels < 1 || channels > 8 || frames == 0 || frames > std::size_t (0x7fffffff)) return false;
    constexpr std::size_t chunk = 1 << 16;
    {
        juce::FlacAudioFormat flac;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream> (dest, false);
        auto writer = flac.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                        .withSampleRate (flacNominalRate)
                                                        .withNumChannels (int (channels))
                                                        .withBitsPerSample (24));
        if (writer == nullptr) return false;
        std::vector<const float*> src (channels);
        for (std::size_t pos = 0; pos < frames; pos += chunk)
        {
            for (std::size_t c = 0; c < channels; ++c) src[c] = audio.channels[c].data() + pos;
            if (! writer->writeFromFloatArrays (src.data(), int (channels), int (std::min (chunk, frames - pos)))) return false;
        }
    } // the writer finishes the stream here

    auto reader = openFlac (dest.getData(), dest.getSize());
    if (reader == nullptr || std::size_t (reader->lengthInSamples) != frames || reader->numChannels != channels) return false;
    std::vector<std::vector<float>> back (channels, std::vector<float> (chunk));
    std::vector<float*> dst (channels);
    for (std::size_t c = 0; c < channels; ++c) dst[c] = back[c].data();
    for (std::size_t pos = 0; pos < frames; pos += chunk)
    {
        const auto n = std::min (chunk, frames - pos);
        if (! reader->read (dst.data(), int (channels), juce::int64 (pos), int (n))) return false;
        for (std::size_t c = 0; c < channels; ++c)
            if (std::memcmp (back[c].data(), audio.channels[c].data() + pos, n * sizeof (float)) != 0) return false;
    }
    return true;
}

std::shared_ptr<const AudioBlobCache::Blob> encodeAudio (const std::shared_ptr<const AudioData>& audio, AudioBlobCache* cache)
{
    if (cache != nullptr)
        if (auto hit = cache->find (audio)) return hit;
    auto blob = std::make_shared<AudioBlobCache::Blob>();
    if (encodeFlacExact (*audio, blob->data))
        blob->encoding = encodingFlac;
    else
    {
        blob->encoding = encodingPackedFloat;
        blob->data.reset();
        juce::MemoryOutputStream out (blob->data, false);
        for (const auto& c : audio->channels)
        {
            juce::MemoryBlock packed;
            packFloats (c.data(), c.size(), packed);
            putBlock (out, packed.getData(), packed.getSize());
        }
        out.flush();
    }
    if (cache != nullptr) cache->store (audio, blob);
    return blob;
}

// ---- reading helpers ----------------------------------------------------------------------------

/** Bounds-checked little-endian reader. Reading past the end yields zeros (so records written by an older
    version, with fewer fields, read as defaults) and never touches memory outside the data. */
struct In
{
    const char* p = nullptr;
    const char* end = nullptr;

    std::size_t remaining() const { return std::size_t (end - p); }
    bool atEnd() const { return p >= end; }
    const char* take (std::size_t n)
    {
        if (remaining() < n) { p = end; return nullptr; }
        const char* at = p;
        p += n;
        return at;
    }
    std::int32_t i32() { auto* a = take (4); return a ? std::int32_t (juce::ByteOrder::littleEndianInt (a)) : 0; }
    std::int64_t i64() { auto* a = take (8); return a ? std::int64_t (juce::ByteOrder::littleEndianInt64 (a)) : 0; }
    bool boolean() { auto* a = take (1); return a != nullptr && *a != 0; }
    float f32()
    {
        const auto bits = std::uint32_t (i32());
        float f;
        std::memcpy (&f, &bits, 4);
        return f;
    }
    double f64()
    {
        const auto bits = std::uint64_t (i64());
        double d;
        std::memcpy (&d, &bits, 8);
        return d;
    }
    std::string str()
    {
        const auto n = i32();
        if (n <= 0) return {};
        auto* a = take (std::size_t (n));
        return a ? std::string (a, std::size_t (n)) : std::string();
    }
    In block()
    {
        const auto n = i64();
        if (n < 0 || std::size_t (n) > remaining()) { p = end; return {}; }
        In sub { p, p + n };
        p += n;
        return sub;
    }
    /** A count that cannot be larger than what the remaining bytes could hold. */
    std::size_t count (std::size_t minBytesEach)
    {
        const auto n = i32();
        if (n < 0 || std::size_t (n) * minBytesEach > remaining()) { p = end; return 0; }
        return std::size_t (n);
    }
};

bool getPackedFloats (In& in, std::vector<float>& v)
{
    const auto n = in.i64();
    In packed = in.block();
    if (n < 0 || n > (std::int64_t (1) << 34)) return false;
    v.assign (std::size_t (n), 0.0f);
    return n == 0 || unpackFloats (packed.p, packed.remaining(), v.data(), v.size());
}

void putNote (juce::OutputStream& out, const Note& n)
{
    putRecord (out, [&] (juce::OutputStream& r)
    {
        r.writeInt64 (juce::int64 (n.id));
        r.writeInt (int (n.kind));
        r.writeDouble (n.srcStart);
        r.writeDouble (n.srcEnd);
        r.writeFloat (n.detectedPitch);
        r.writeFloat (n.detectedRms);
        r.writeFloat (n.detectedPeak);
        r.writeDouble (n.start);
        r.writeDouble (n.end);
        r.writeInt (int (n.timeHandles.size()));
        for (const auto& h : n.timeHandles) { r.writeDouble (h.srcTime); r.writeDouble (h.dstTime); }
        r.writeFloat (n.pitchShift);
        r.writeFloat (n.pitchModulation);
        r.writeFloat (n.pitchDrift);
        r.writeFloat (n.formantShift);
        r.writeFloat (n.gainDb);
        r.writeFloat (n.fadeIn);
        r.writeFloat (n.fadeOut);
        r.writeFloat (n.attackSpeed);
        r.writeBool (n.muted);
        r.writeBool (n.pitchEditedByHand);
    });
}

Note getNote (In r)
{
    Note n;
    n.id = NoteId (r.i64());
    n.kind = NoteKind (r.i32());
    n.srcStart = r.f64();
    n.srcEnd = r.f64();
    n.detectedPitch = r.f32();
    n.detectedRms = r.f32();
    n.detectedPeak = r.f32();
    n.start = r.f64();
    n.end = r.f64();
    const auto handles = r.count (16);
    for (std::size_t i = 0; i < handles; ++i)
    {
        TimeHandle h;
        h.srcTime = r.f64();
        h.dstTime = r.f64();
        n.timeHandles.push_back (h);
    }
    n.pitchShift = r.f32();
    n.pitchModulation = r.f32();
    n.pitchDrift = r.f32();
    n.formantShift = r.f32();
    n.gainDb = r.f32();
    n.fadeIn = r.f32();
    n.fadeOut = r.f32();
    n.attackSpeed = r.f32();
    n.muted = r.boolean();
    n.pitchEditedByHand = r.boolean();
    return n;
}
} // namespace

// ---- AudioBlobCache ----------------------------------------------------------------------------

std::shared_ptr<const AudioBlobCache::Blob> AudioBlobCache::find (const std::shared_ptr<const AudioData>& audio)
{
    const std::lock_guard<std::mutex> lock (mutex);
    for (const auto& e : entries)
        if (e.first.lock() == audio) return e.second;
    return nullptr;
}

void AudioBlobCache::store (const std::shared_ptr<const AudioData>& audio, std::shared_ptr<const Blob> blob)
{
    const std::lock_guard<std::mutex> lock (mutex);
    entries.erase (std::remove_if (entries.begin(), entries.end(), [] (const auto& e) { return e.first.expired(); }), entries.end());
    entries.emplace_back (audio, std::move (blob));
}

// ---- write -------------------------------------------------------------------------------------

void writeProject (const ProjectData& project, juce::MemoryBlock& dest, AudioBlobCache* cache)
{
    const auto& doc = project.state.doc;
    juce::MemoryOutputStream out (dest, false);
    out.write (projectMagic, 8);
    out.writeInt (currentProjectVersion);

    // audio and analysis are shared objects: each is written once and referenced by index
    std::unordered_map<const AudioData*, int> audioIndex;
    std::unordered_map<const PitchTrack*, int> pitchIndex;
    for (const auto& t : doc.tracks)
    {
        if (t.audio != nullptr && audioIndex.emplace (t.audio.get(), int (audioIndex.size())).second)
        {
            const auto blob = encodeAudio (t.audio, cache);
            putChunk (out, "AUDI", [&] (juce::OutputStream& r)
            {
                r.writeInt (audioIndex[t.audio.get()]);
                r.writeDouble (t.audio->sampleRate);
                r.writeInt (int (t.audio->numChannels()));
                r.writeInt64 (juce::int64 (t.audio->numFrames()));
                r.writeInt (blob->encoding);
                putBlock (r, blob->data.getData(), blob->data.getSize());
            });
        }
        if (t.pitch != nullptr && pitchIndex.emplace (t.pitch.get(), int (pitchIndex.size())).second)
        {
            putChunk (out, "PTCH", [&] (juce::OutputStream& r)
            {
                r.writeInt (pitchIndex[t.pitch.get()]);
                r.writeDouble (t.pitch->hopSeconds);
                putPackedFloats (r, t.pitch->midi);
                putPackedFloats (r, t.pitch->voiced);
                putPackedFloats (r, t.pitch->rms);
                putPackedFloats (r, t.pitch->sibilance);
            });
        }
    }

    putChunk (out, "DOCU", [&] (juce::OutputStream& d)
    {
        d.writeInt64 (juce::int64 (doc.nextId));
        putRecord (d, [&] (juce::OutputStream& r)
        {
            r.writeInt (int (doc.tempo.tempos.size()));
            for (const auto& e : doc.tempo.tempos) { r.writeDouble (e.beat); r.writeDouble (e.bpm); }
            r.writeInt (int (doc.tempo.signatures.size()));
            for (const auto& e : doc.tempo.signatures) { r.writeInt (e.bar); r.writeInt (e.numerator); r.writeInt (e.denominator); }
        });
        putRecord (d, [&] (juce::OutputStream& r)
        {
            r.writeInt (doc.scale.tonic);
            putString (r, doc.scale.name);
            r.writeInt (int (doc.scale.degreeCents.size()));
            for (float c : doc.scale.degreeCents) r.writeFloat (c);
        });
        putRecord (d, [&] (juce::OutputStream& r)
        {
            r.writeDouble (doc.tuning.referenceHz);
            putString (r, doc.tuning.name);
            for (float c : doc.tuning.centsOffset) r.writeFloat (c);
        });
        putRecord (d, [&] (juce::OutputStream& r)
        {
            r.writeInt (int (doc.chords.size()));
            for (const auto& c : doc.chords)
                putRecord (r, [&] (juce::OutputStream& cr)
                {
                    cr.writeDouble (c.startBeat);
                    cr.writeDouble (c.endBeat);
                    cr.writeInt (c.root);
                    putString (cr, c.quality);
                    cr.writeInt (c.bass);
                });
        });
        d.writeInt (int (doc.tracks.size()));
        for (const auto& t : doc.tracks)
            putRecord (d, [&] (juce::OutputStream& r)
            {
                r.writeInt64 (juce::int64 (t.id));
                putString (r, t.name);
                r.writeInt (int (t.colour));
                r.writeInt (int (t.algorithm));
                r.writeInt (t.audio != nullptr ? audioIndex[t.audio.get()] : -1);
                r.writeInt (t.pitch != nullptr ? pitchIndex[t.pitch.get()] : -1);
                r.writeDouble (t.offset);
                r.writeFloat (t.gainDb);
                r.writeFloat (t.pan);
                r.writeBool (t.mute);
                r.writeBool (t.solo);
                r.writeBool (t.showAsReference);
                putRecord (r, [&] (juce::OutputStream& x)
                {
                    const auto it = project.state.extras.find (t.id);
                    const TrackExtra extra = it != project.state.extras.end() ? it->second : TrackExtra();
                    putString (x, extra.sourceFile);
                    x.writeInt (int (extra.material.size()));
                    for (const auto& m : extra.material) { x.writeDouble (m.start); x.writeDouble (m.end); }
                });
                r.writeInt (int (t.notes.size()));
                for (const auto& n : t.notes) putNote (r, n);
                r.writeInt (int (t.removedSource.size()));
                for (const auto& x : t.removedSource) { r.writeDouble (x.start); r.writeDouble (x.end); }
            });
    });

    putChunk (out, "SETT", [&] (juce::OutputStream& r)
    {
        const auto& s = project.settings;
        r.writeInt64 (juce::int64 (s.activeTrack));
        r.writeInt (int (s.selection.size()));
        for (auto id : s.selection) r.writeInt64 (juce::int64 (id));
        r.writeInt (int (s.snap.pitchSnap));
        r.writeBool (s.snap.timeSnap);
        r.writeDouble (s.snap.gridBeats);
        r.writeBool (s.snap.gridTriplets);
        r.writeFloat (s.masterGainDb);
        r.writeBool (s.cycleEnabled);
        r.writeDouble (s.cycleStart);
        r.writeDouble (s.cycleEnd);
        r.writeDouble (s.position);
        juce::MemoryOutputStream tree;
        if (s.uiState.isValid()) s.uiState.writeToStream (tree);
        putBlock (r, tree.getData(), tree.getDataSize());
    });
    out.flush();
}

// ---- read --------------------------------------------------------------------------------------

bool looksLikeProject (const void* data, std::size_t size)
{
    return data != nullptr && size >= 12 && std::memcmp (data, projectMagic, 8) == 0;
}

juce::Result readProject (const void* data, std::size_t size, ProjectData& dest)
{
    if (! looksLikeProject (data, size)) return juce::Result::fail ("Not a VibeMelo project");
    In in { static_cast<const char*> (data) + 8, static_cast<const char*> (data) + size };
    const int version = in.i32();
    if (version > currentProjectVersion)
        return juce::Result::fail ("This project was saved by a newer version of VibeMelo (format " + juce::String (version) + ")");
    if (version < 1) return juce::Result::fail ("Damaged project (bad version)");

    std::map<int, std::shared_ptr<const AudioData>> audios;
    std::map<int, std::shared_ptr<const PitchTrack>> pitches;
    In docChunk, settingsChunk;
    bool haveDoc = false;

    while (in.remaining() >= 12)
    {
        const std::string id (in.take (4), 4);
        In r = in.block();
        if (id == "AUDI")
        {
            const int index = r.i32();
            auto audio = std::make_shared<AudioData>();
            audio->sampleRate = r.f64();
            const int channels = r.i32();
            const auto frames = r.i64();
            const int encoding = r.i32();
            In blob = r.block();
            if (channels < 0 || channels > 64 || frames < 0 || ! (audio->sampleRate > 0.0)) return juce::Result::fail ("Damaged project (audio header)");
            if (encoding == encodingFlac)
            {
                auto reader = openFlac (blob.p, blob.remaining());
                if (reader == nullptr || reader->lengthInSamples != frames || int (reader->numChannels) != channels)
                    return juce::Result::fail ("Damaged project (audio data)");
                audio->channels.assign (std::size_t (channels), std::vector<float> (std::size_t (frames)));
                std::vector<float*> dst;
                constexpr std::int64_t chunk = 1 << 16;
                for (std::int64_t pos = 0; pos < frames; pos += chunk)
                {
                    dst.clear();
                    for (auto& c : audio->channels) dst.push_back (c.data() + pos);
                    if (! reader->read (dst.data(), channels, pos, int (std::min (chunk, frames - pos))))
                        return juce::Result::fail ("Damaged project (audio data)");
                }
            }
            else if (encoding == encodingPackedFloat)
            {
                for (int c = 0; c < channels; ++c)
                {
                    In packed = blob.block();
                    if (std::size_t (frames) > (std::size_t (1) << 34)) return juce::Result::fail ("Damaged project (audio size)");
                    std::vector<float> samples (static_cast<std::size_t> (frames));
                    if (frames > 0 && ! unpackFloats (packed.p, packed.remaining(), samples.data(), samples.size()))
                        return juce::Result::fail ("Damaged project (audio data)");
                    audio->channels.push_back (std::move (samples));
                }
            }
            else
                return juce::Result::fail ("Unknown audio encoding in project");
            audios[index] = std::move (audio);
        }
        else if (id == "PTCH")
        {
            const int index = r.i32();
            auto pitch = std::make_shared<PitchTrack>();
            pitch->hopSeconds = r.f64();
            if (! (getPackedFloats (r, pitch->midi) && getPackedFloats (r, pitch->voiced) && getPackedFloats (r, pitch->rms)
                   && getPackedFloats (r, pitch->sibilance)))
                return juce::Result::fail ("Damaged project (analysis data)");
            pitches[index] = std::move (pitch);
        }
        else if (id == "DOCU") { docChunk = r; haveDoc = true; }
        else if (id == "SETT") settingsChunk = r;
        // anything else: written by a later version, skipped
    }
    if (! haveDoc) return juce::Result::fail ("Damaged project (no document)");

    ProjectData project;
    auto& doc = project.state.doc;
    {
        In d = docChunk;
        doc.nextId = std::uint64_t (d.i64());
        {
            In r = d.block();
            doc.tempo.tempos.clear();
            doc.tempo.signatures.clear();
            for (auto n = r.count (16); n > 0; --n)
            {
                TempoEvent e;
                e.beat = r.f64();
                e.bpm = r.f64();
                doc.tempo.tempos.push_back (e);
            }
            for (auto n = r.count (12); n > 0; --n)
            {
                TimeSignatureEvent e;
                e.bar = r.i32();
                e.numerator = r.i32();
                e.denominator = r.i32();
                doc.tempo.signatures.push_back (e);
            }
            if (doc.tempo.tempos.empty()) doc.tempo.tempos.push_back ({});
            if (doc.tempo.signatures.empty()) doc.tempo.signatures.push_back ({});
        }
        {
            In r = d.block();
            doc.scale.tonic = r.i32();
            doc.scale.name = r.str();
            doc.scale.degreeCents.clear();
            for (auto n = r.count (4); n > 0; --n) doc.scale.degreeCents.push_back (r.f32());
        }
        {
            In r = d.block();
            doc.tuning.referenceHz = r.f64();
            doc.tuning.name = r.str();
            for (auto& c : doc.tuning.centsOffset) c = r.f32();
        }
        {
            In r = d.block();
            for (auto n = r.count (8); n > 0; --n)
            {
                In c = r.block();
                ChordEvent e;
                e.startBeat = c.f64();
                e.endBeat = c.f64();
                e.root = c.i32();
                e.quality = c.str();
                e.bass = c.i32();
                doc.chords.push_back (e);
            }
        }
        for (auto numTracks = d.count (8); numTracks > 0; --numTracks)
        {
            In r = d.block();
            Track t;
            t.id = TrackId (r.i64());
            t.name = r.str();
            t.colour = std::uint32_t (r.i32());
            t.algorithm = Algorithm (r.i32());
            const int audioIndex = r.i32();
            const int pitchIndex = r.i32();
            if (audioIndex >= 0)
            {
                const auto it = audios.find (audioIndex);
                if (it == audios.end()) return juce::Result::fail ("Damaged project (missing audio)");
                t.audio = it->second;
            }
            if (pitchIndex >= 0)
            {
                const auto it = pitches.find (pitchIndex);
                if (it == pitches.end()) return juce::Result::fail ("Damaged project (missing analysis)");
                t.pitch = it->second;
            }
            t.offset = r.f64();
            t.gainDb = r.f32();
            t.pan = r.f32();
            t.mute = r.boolean();
            t.solo = r.boolean();
            t.showAsReference = r.boolean();
            {
                In x = r.block();
                TrackExtra extra;
                extra.sourceFile = juce::String::fromUTF8 (x.str().c_str());
                for (auto n = x.count (16); n > 0; --n)
                {
                    TimeRange m;
                    m.start = x.f64();
                    m.end = x.f64();
                    extra.material.push_back (m);
                }
                if (extra.sourceFile.isNotEmpty() || ! extra.material.empty()) project.state.extras[t.id] = extra;
            }
            for (auto n = r.count (8); n > 0; --n) t.notes.push_back (getNote (r.block()));
            for (auto n = r.count (16); n > 0; --n)
            {
                const double a = r.f64(), b = r.f64();
                t.addRemovedSource (a, b);
            }
            doc.tracks.push_back (std::move (t));
        }
    }
    if (settingsChunk.p != nullptr)
    {
        In r = settingsChunk;
        auto& s = project.settings;
        s.activeTrack = TrackId (r.i64());
        for (auto n = r.count (8); n > 0; --n) s.selection.insert (NoteId (r.i64()));
        s.snap.pitchSnap = PitchSnap (r.i32());
        s.snap.timeSnap = r.boolean();
        s.snap.gridBeats = r.f64();
        s.snap.gridTriplets = r.boolean();
        s.masterGainDb = r.f32();
        s.cycleEnabled = r.boolean();
        s.cycleStart = r.f64();
        s.cycleEnd = r.f64();
        s.position = r.f64();
        In tree = r.block();
        if (tree.remaining() > 0)
        {
            auto ui = juce::ValueTree::readFromData (tree.p, tree.remaining());
            if (ui.isValid()) s.uiState = ui;
        }
    }
    dest = std::move (project);
    return juce::Result::ok();
}

juce::Result saveProjectFile (const juce::File& file, const ProjectData& project, AudioBlobCache* cache)
{
    juce::MemoryBlock data;
    writeProject (project, data, cache);
    file.getParentDirectory().createDirectory();
    if (! file.replaceWithData (data.getData(), data.getSize())) // writes a temporary file, then swaps it in
        return juce::Result::fail ("Cannot write " + file.getFullPathName());
    return juce::Result::ok();
}

juce::Result loadProjectFile (const juce::File& file, ProjectData& dest)
{
    juce::MemoryBlock data;
    if (! file.existsAsFile() || ! file.loadFileAsData (data)) return juce::Result::fail ("Cannot read " + file.getFullPathName());
    return readProject (data.getData(), data.getSize(), dest);
}
} // namespace vm

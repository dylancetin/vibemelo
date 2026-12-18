// vibemelo-cli: analyse, edit and render audio without a GUI. For scripting and end-to-end checks of the
// analysis and resynthesis. Run without arguments for usage.
#include "Core/Analysis/Analysis.h"
#include "Core/DSP/Renderer.h"
#include "Engine/AudioFileIO.h"
#include "Engine/Export.h"
#include "Engine/ProjectFile.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <map>

namespace
{
using namespace vm;

const char* usageText = R"(vibemelo-cli - VibeMelo without the GUI

  vibemelo-cli analyze <audio> [--json <out.json>] [--notes <count>|all] [--algorithm <a>]
      Analyses an audio file and prints a summary and the detected notes.

  vibemelo-cli render <audio|project.vibemelo> <out.wav|.aiff|.flac> [edits] [--rate <hz>] [--bits 16|24|32]
      Analyses the audio (or loads the project), applies the edits to every note and renders the result.
      Without edits the output should reproduce the input; the difference is reported.

  vibemelo-cli project <audio> <out.vibemelo> [edits] [--algorithm <a>]
      Analyses an audio file and saves it as a project (audio and analysis included).

  vibemelo-cli info <project.vibemelo>
      Prints what a project contains.

  edits:
      --shift <semitones>     transpose all pitched notes
      --formant <semitones>   shift the formants of all pitched notes
      --modulation <0..1>     scale vibrato and fast pitch movement (1 = as sung, 0 = flat)
      --drift <0..1>          scale slow pitch movement (1 = as sung, 0 = none)
      --stretch <ratio>       stretch time (2 = twice as long)
      --gain <dB>             change the level of all notes
  other:
      --algorithm melodic|percussive|universal   (default melodic)
      --quiet                 no progress output

Supported input: WAV, AIFF, FLAC, OGG, MP3. Exit code 0 on success, 1 on errors, 2 on wrong usage.
)";

struct UsageError
{
    juce::String message;
};
struct Failure
{
    juce::String message;
};

struct Args
{
    juce::StringArray positional;
    std::map<juce::String, juce::String> options;

    bool has (const juce::String& name) const { return options.count (name) != 0; }
    juce::String get (const juce::String& name, const juce::String& fallback = {}) const
    {
        const auto it = options.find (name);
        return it != options.end() ? it->second : fallback;
    }
    double number (const juce::String& name, double fallback) const
    {
        if (! has (name)) return fallback;
        const auto text = get (name);
        if (! text.containsOnly ("0123456789.-+eE") || text.isEmpty()) throw UsageError { "--" + name + " needs a number, got '" + text + "'" };
        return text.getDoubleValue();
    }
};

Args parseArgs (int argc, char** argv, const juce::StringArray& known)
{
    Args args;
    for (int i = 2; i < argc; ++i)
    {
        const juce::String a { juce::CharPointer_UTF8 (argv[i]) };
        if (a.startsWith ("--"))
        {
            const auto name = a.substring (2);
            if (! known.contains (name)) throw UsageError { "unknown option " + a };
            if (name == "quiet") { args.options[name] = "1"; continue; }
            if (i + 1 >= argc) throw UsageError { a + " needs a value" };
            args.options[name] = juce::String (juce::CharPointer_UTF8 (argv[++i]));
        }
        else
            args.positional.add (a);
    }
    return args;
}

juce::File fileArg (const juce::String& path) { return juce::File::getCurrentWorkingDirectory().getChildFile (path); }

Algorithm algorithmArg (const Args& args)
{
    const auto name = args.get ("algorithm", "melodic").toLowerCase();
    if (name == "melodic") return Algorithm::Melodic;
    if (name == "percussive") return Algorithm::Percussive;
    if (name == "universal") return Algorithm::Universal;
    throw UsageError { "unknown algorithm '" + name + "'" };
}

const char* algorithmName (Algorithm a)
{
    return a == Algorithm::Melodic ? "melodic" : a == Algorithm::Percussive ? "percussive" : "universal";
}
const char* kindName (NoteKind k) { return k == NoteKind::Pitched ? "pitched" : k == NoteKind::Sibilant ? "sibilant" : "noise"; }

juce::String pitchName (double midi)
{
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int nearest = int (std::lround (midi));
    const int cents = int (std::lround ((midi - nearest) * 100.0));
    return juce::String (names[((nearest % 12) + 12) % 12]) + juce::String (nearest / 12 - 1)
           + (cents >= 0 ? " +" : " -") + juce::String (std::abs (cents)).paddedLeft ('0', 2) + "c";
}

juce::String db (double gain) { return gain > 1.0e-9 ? juce::String (gainToDb (gain), 1) : juce::String ("-inf"); }

double secondsSince (std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
}

/** Prints "label .......... done" to stderr as the work advances. */
struct Progress
{
    Progress (const char* label, bool quietMode) : quiet (quietMode)
    {
        if (! quiet) std::fprintf (stderr, "%s ", label);
    }
    ~Progress()
    {
        if (! quiet) std::fprintf (stderr, " done\n");
    }
    bool operator() (float p)
    {
        const int now = std::clamp (int (p * 20.0f), 0, 20);
        for (; ! quiet && dots < now; ++dots) std::fputc ('.', stderr);
        std::fflush (stderr);
        return true;
    }
    bool quiet;
    int dots = 0;
};

struct Analysed
{
    ProjectState state;
    TrackId track = 0;
    double loadSeconds = 0.0, analysisSeconds = 0.0;
};

Analysed analyseFile (const juce::File& file, Algorithm algorithm, bool quiet)
{
    Analysed out;
    juce::String error;
    auto start = std::chrono::steady_clock::now();
    std::shared_ptr<const AudioData> audio;
    {
        Progress progress ("Loading  ", quiet);
        audio = loadAudioFile (file, error, std::ref (progress));
    }
    if (audio == nullptr) throw Failure { error };
    out.loadSeconds = secondsSince (start);

    AnalysisOptions options;
    options.algorithm = algorithm;
    AnalysisResult result;
    start = std::chrono::steady_clock::now();
    {
        Progress progress ("Analysing", quiet);
        result = analyzeAudio (*audio, options, std::ref (progress));
    }
    out.analysisSeconds = secondsSince (start);
    if (result.pitch == nullptr) throw Failure { "The analysis returned no pitch track" };

    auto& doc = out.state.doc;
    Track t;
    t.id = out.track = doc.newId();
    t.name = file.getFileNameWithoutExtension().toStdString();
    t.algorithm = algorithm;
    t.audio = audio;
    t.pitch = result.pitch;
    t.notes = std::move (result.notes);
    for (auto& n : t.notes) n.id = doc.newId();
    doc.tracks.push_back (std::move (t));
    out.state.extras[out.track].sourceFile = file.getFullPathName();
    return out;
}

/** Applies the global edit options to every note. Returns a description of what was applied ("" if nothing). */
juce::String applyEdits (Document& doc, const Args& args)
{
    juce::StringArray applied;
    const double shift = args.number ("shift", 0.0), formant = args.number ("formant", 0.0), gain = args.number ("gain", 0.0);
    const double stretch = args.number ("stretch", 1.0);
    if (! (stretch > 0.0)) throw UsageError { "--stretch must be positive" };
    for (auto& t : doc.tracks)
        for (auto& n : t.notes)
        {
            if (n.kind == NoteKind::Pitched)
            {
                n.pitchShift += float (shift);
                n.formantShift += float (formant);
                if (args.has ("modulation")) n.pitchModulation = float (args.number ("modulation", 1.0));
                if (args.has ("drift")) n.pitchDrift = float (args.number ("drift", 1.0));
            }
            n.gainDb += float (gain);
            if (stretch != 1.0)
            {
                n.start = t.offset + (n.start - t.offset) * stretch;
                n.end = t.offset + (n.end - t.offset) * stretch;
                for (auto& h : n.timeHandles) h.dstTime = t.offset + (h.dstTime - t.offset) * stretch;
            }
        }
    if (shift != 0.0) applied.add ("shift " + juce::String (shift, 2) + " st");
    if (formant != 0.0) applied.add ("formant " + juce::String (formant, 2) + " st");
    if (args.has ("modulation")) applied.add ("modulation x" + juce::String (args.number ("modulation", 1.0), 2));
    if (args.has ("drift")) applied.add ("drift x" + juce::String (args.number ("drift", 1.0), 2));
    if (stretch != 1.0) applied.add ("stretch x" + juce::String (stretch, 3));
    if (gain != 0.0) applied.add ("gain " + juce::String (gain, 1) + " dB");
    return applied.joinIntoString (", ");
}

void row (const char* label, const juce::String& value) { std::printf ("%-12s %s\n", label, value.toRawUTF8()); }

juce::String audioDescription (const AudioData& a)
{
    return juce::String (a.duration(), 3) + " s, " + juce::String (a.sampleRate, 0) + " Hz, " + juce::String (int (a.numChannels()))
           + (a.numChannels() == 1 ? " channel" : " channels");
}

void printNotes (const Track& t, int limit)
{
    std::printf ("\n%5s %9s %9s %8s  %-8s %-9s %7s %7s %7s  %s\n", "#", "start", "end", "dur", "kind", "pitch", "midi", "rms dB", "peak dB", "edits");
    int index = 0;
    for (const auto& n : t.notes)
    {
        if (++index > limit)
        {
            std::printf ("  ... %d more (use --notes all)\n", int (t.notes.size()) - limit);
            break;
        }
        juce::StringArray edits;
        if (n.pitchShift != 0.0f) edits.add ("shift " + juce::String (n.pitchShift, 2));
        if (n.formantShift != 0.0f) edits.add ("formant " + juce::String (n.formantShift, 2));
        if (n.pitchModulation != 1.0f) edits.add ("mod x" + juce::String (n.pitchModulation, 2));
        if (n.pitchDrift != 1.0f) edits.add ("drift x" + juce::String (n.pitchDrift, 2));
        if (n.gainDb != 0.0f) edits.add ("gain " + juce::String (n.gainDb, 1));
        if (std::abs (n.duration() - n.srcDuration()) > 1.0e-9) edits.add ("stretch x" + juce::String (n.duration() / std::max (1.0e-9, n.srcDuration()), 3));
        else if (std::abs (n.start - (n.srcStart + t.offset)) > 1.0e-9) edits.add ("moved " + juce::String (n.start - n.srcStart - t.offset, 3) + " s");
        if (n.fadeIn != 0.0f) edits.add ("fade in " + juce::String (juce::roundToInt (n.fadeIn * 1000.0f)) + " ms");
        if (n.fadeOut != 0.0f) edits.add ("fade out " + juce::String (juce::roundToInt (n.fadeOut * 1000.0f)) + " ms");
        if (n.attackSpeed != 0.0f) edits.add ("attack " + juce::String (n.attackSpeed, 2));
        if (! n.timeHandles.empty()) edits.add (juce::String (int (n.timeHandles.size())) + (n.timeHandles.size() == 1 ? " handle" : " handles"));
        if (n.muted) edits.add ("muted");
        const bool pitched = n.kind == NoteKind::Pitched;
        std::printf ("%5d %9.3f %9.3f %8.3f  %-8s %-9s %7s %7s %7s  %s\n", index, n.start, n.end, n.duration(), kindName (n.kind),
                     pitched ? pitchName (double (n.pitch())).toRawUTF8() : "-",
                     pitched ? juce::String (n.pitch(), 2).toRawUTF8() : "-",
                     db (double (n.detectedRms)).toRawUTF8(), db (double (n.detectedPeak)).toRawUTF8(), edits.joinIntoString (", ").toRawUTF8());
    }
}

struct NoteStats
{
    int pitched = 0, sibilant = 0, noise = 0, edited = 0;
    double covered = 0.0, lowest = 1.0e9, highest = -1.0e9, median = 0.0;
};

NoteStats noteStats (const Track& t)
{
    NoteStats s;
    std::vector<double> pitches;
    for (const auto& n : t.notes)
    {
        if (n.kind == NoteKind::Pitched)
        {
            ++s.pitched;
            pitches.push_back (double (n.pitch()));
            s.lowest = std::min (s.lowest, double (n.pitch()));
            s.highest = std::max (s.highest, double (n.pitch()));
        }
        else if (n.kind == NoteKind::Sibilant) ++s.sibilant;
        else ++s.noise;
        if (n.isEdited (t.offset)) ++s.edited;
        s.covered += n.duration();
    }
    if (! pitches.empty())
    {
        std::nth_element (pitches.begin(), pitches.begin() + std::ptrdiff_t (pitches.size() / 2), pitches.end());
        s.median = pitches[pitches.size() / 2];
    }
    return s;
}

juce::String notesSummary (const Track& t, const NoteStats& s)
{
    return juce::String (int (t.notes.size())) + " (" + juce::String (s.pitched) + " pitched, " + juce::String (s.sibilant) + " sibilant, "
           + juce::String (s.noise) + " noise)";
}

juce::String scaleName (const Scale& s)
{
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return juce::String (names[((s.tonic % 12) + 12) % 12]) + " " + juce::String (s.name);
}

// ---- commands ----------------------------------------------------------------------------------

int analyzeCommand (int argc, char** argv)
{
    const auto args = parseArgs (argc, argv, { "json", "notes", "algorithm", "quiet" });
    if (args.positional.size() != 1) throw UsageError { "analyze needs exactly one input file" };
    const auto file = fileArg (args.positional[0]);
    const auto analysed = analyseFile (file, algorithmArg (args), args.has ("quiet"));
    const auto& t = analysed.state.doc.tracks.front();
    const auto& audio = *t.audio;
    const auto& pitch = *t.pitch;
    const auto stats = noteStats (t);

    const auto key = detectKey ({ &t });
    const auto tempo = detectTempo (audio);
    std::size_t voiced = 0;
    for (float v : pitch.voiced)
        if (v >= 0.5f) ++voiced;

    row ("File", file.getFullPathName());
    row ("Audio", audioDescription (audio));
    row ("Algorithm", algorithmName (t.algorithm));
    row ("Analysis", juce::String (analysed.analysisSeconds, 2) + " s (" + juce::String (juce::roundToInt (std::min (1.0e9, audio.duration() / std::max (1.0e-6, analysed.analysisSeconds))))
                         + "x real time)");
    row ("Pitch track", juce::String (int (pitch.numFrames())) + " frames, hop " + juce::String (pitch.hopSeconds * 1000.0, 2) + " ms, "
                            + juce::String (pitch.numFrames() > 0 ? 100.0 * double (voiced) / double (pitch.numFrames()) : 0.0, 1) + "% voiced");
    row ("Notes", notesSummary (t, stats) + ", covering " + juce::String (stats.covered, 3) + " s ("
                      + juce::String (audio.duration() > 0 ? 100.0 * stats.covered / audio.duration() : 0.0, 1) + "% of the audio)");
    if (stats.pitched > 0)
        row ("Pitch range", pitchName (stats.lowest) + " .. " + pitchName (stats.highest) + ", median " + pitchName (stats.median));
    row ("Key", scaleName (key.scale) + " (confidence " + juce::String (key.confidence, 2) + ")");
    row ("Tempo", juce::String (tempo.bpm, 1) + " bpm, first beat at " + juce::String (tempo.firstBeatSeconds, 3) + " s (confidence "
                      + juce::String (tempo.confidence, 2) + ")");

    const auto notesOption = args.get ("notes", "40");
    printNotes (t, notesOption == "all" ? std::numeric_limits<int>::max() : std::max (0, notesOption.getIntValue()));

    if (args.has ("json"))
    {
        auto* root = new juce::DynamicObject();
        juce::var rootVar (root);
        root->setProperty ("file", file.getFullPathName());
        root->setProperty ("duration", audio.duration());
        root->setProperty ("sampleRate", audio.sampleRate);
        root->setProperty ("channels", int (audio.numChannels()));
        root->setProperty ("algorithm", algorithmName (t.algorithm));
        root->setProperty ("analysisSeconds", analysed.analysisSeconds);
        auto* pitchObject = new juce::DynamicObject();
        pitchObject->setProperty ("frames", int (pitch.numFrames()));
        pitchObject->setProperty ("hopSeconds", pitch.hopSeconds);
        pitchObject->setProperty ("voicedFraction", pitch.numFrames() > 0 ? double (voiced) / double (pitch.numFrames()) : 0.0);
        root->setProperty ("pitchTrack", juce::var (pitchObject));
        auto* keyObject = new juce::DynamicObject();
        keyObject->setProperty ("tonic", key.scale.tonic);
        keyObject->setProperty ("name", juce::String (key.scale.name));
        keyObject->setProperty ("confidence", key.confidence);
        root->setProperty ("key", juce::var (keyObject));
        auto* tempoObject = new juce::DynamicObject();
        tempoObject->setProperty ("bpm", tempo.bpm);
        tempoObject->setProperty ("firstBeatSeconds", tempo.firstBeatSeconds);
        tempoObject->setProperty ("confidence", tempo.confidence);
        root->setProperty ("tempo", juce::var (tempoObject));
        auto* summary = new juce::DynamicObject();
        summary->setProperty ("notes", int (t.notes.size()));
        summary->setProperty ("pitched", stats.pitched);
        summary->setProperty ("sibilant", stats.sibilant);
        summary->setProperty ("noise", stats.noise);
        summary->setProperty ("coveredSeconds", stats.covered);
        root->setProperty ("summary", juce::var (summary));
        juce::Array<juce::var> notes;
        for (const auto& n : t.notes)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", juce::int64 (n.id));
            o->setProperty ("kind", kindName (n.kind));
            o->setProperty ("start", n.start);
            o->setProperty ("end", n.end);
            o->setProperty ("srcStart", n.srcStart);
            o->setProperty ("srcEnd", n.srcEnd);
            o->setProperty ("pitch", n.detectedPitch);
            o->setProperty ("pitchName", n.kind == NoteKind::Pitched ? pitchName (double (n.detectedPitch)) : juce::String());
            o->setProperty ("rms", n.detectedRms);
            o->setProperty ("peak", n.detectedPeak);
            notes.add (juce::var (o));
        }
        root->setProperty ("notes", notes);
        const auto jsonFile = fileArg (args.get ("json"));
        if (! jsonFile.replaceWithText (juce::JSON::toString (rootVar))) throw Failure { "Cannot write " + jsonFile.getFullPathName() };
        std::printf ("\n");
        row ("JSON", jsonFile.getFullPathName());
    }
    return 0;
}

ProjectData loadOrAnalyse (const juce::File& input, const Args& args, juce::String& sourceDescription)
{
    ProjectData project;
    if (input.hasFileExtension ("vibemelo"))
    {
        const auto result = loadProjectFile (input, project);
        if (result.failed()) throw Failure { result.getErrorMessage() };
        sourceDescription = "project, " + juce::String (int (project.state.doc.tracks.size())) + " track(s)";
        return project;
    }
    auto analysed = analyseFile (input, algorithmArg (args), args.has ("quiet"));
    const auto& t = analysed.state.doc.tracks.front();
    sourceDescription = audioDescription (*t.audio) + "; " + notesSummary (t, noteStats (t));
    project.state = std::move (analysed.state);
    project.settings.activeTrack = analysed.track;
    return project;
}

int renderCommand (int argc, char** argv)
{
    const auto args = parseArgs (argc, argv, { "shift", "formant", "modulation", "drift", "stretch", "gain", "rate", "bits", "algorithm", "quiet" });
    if (args.positional.size() != 2) throw UsageError { "render needs an input and an output file" };
    const auto input = fileArg (args.positional[0]), output = fileArg (args.positional[1]);
    juce::String source;
    auto project = loadOrAnalyse (input, args, source);
    auto& doc = project.state.doc;
    const auto edits = applyEdits (doc, args);

    ExportOptions options;
    options.file = output;
    options.format = audioFileFormatForExtension (output.getFileName());
    options.sampleRate = args.number ("rate", 0.0);
    options.bitDepth = int (args.number ("bits", 24));
    options.masterGainDb = project.settings.masterGainDb;
    // a single track renders with its own channel count; several tracks render as the stereo mix
    if (doc.tracks.size() == 1) options.track = doc.tracks.front().id;
    const double rate = resolveExportSampleRate (doc, options);

    // render to memory first (to measure it), then write
    std::vector<std::vector<float>> rendered;
    const auto start = std::chrono::steady_clock::now();
    {
        Progress progress ("Rendering", args.has ("quiet"));
        const auto result = renderOffline (doc, options.track, rate, 0.0, -1.0, rendered, std::ref (progress), nullptr,
                                          &project.state.extras);
        if (result.failed()) throw Failure { result.getErrorMessage() };
    }
    const double renderSeconds = secondsSince (start);
    if (options.track == 0)
    {
        const auto master = float (dbToGain (double (options.masterGainDb)));
        for (auto& c : rendered)
            for (auto& v : c) v *= master;
    }
    AudioData out;
    out.sampleRate = rate;
    out.channels = std::move (rendered);
    const auto written = writeAudioFile (output, out, options.format, options.bitDepth);
    if (written.failed()) throw Failure { written.getErrorMessage() };

    double peak = 0.0, sumSquares = 0.0;
    for (const auto& c : out.channels)
        for (float v : c)
        {
            peak = std::max (peak, double (std::abs (v)));
            sumSquares += double (v) * double (v);
        }
    const double rms = out.numFrames() > 0 ? std::sqrt (sumSquares / double (out.numFrames() * out.numChannels())) : 0.0;

    row ("Input", input.getFullPathName());
    row ("Source", source);
    row ("Edits", edits.isEmpty() ? juce::String ("none") : edits);
    row ("Output", output.getFullPathName());
    row ("Rendered", audioDescription (out) + ", " + juce::String (options.bitDepth) + " bit");
    row ("Level", "peak " + db (peak) + " dB, rms " + db (rms) + " dB" + (peak > 1.0 ? "  (CLIPS in integer formats)" : ""));
    row ("Render time", juce::String (renderSeconds, 2) + " s (" + juce::String (juce::roundToInt (out.duration() / std::max (1.0e-6, renderSeconds))) + "x real time)");

    // With no edits the render must reproduce the source: report how close it is.
    if (edits.isEmpty() && doc.tracks.size() == 1 && doc.tracks.front().audio != nullptr && doc.tracks.front().audio->sampleRate == rate)
    {
        const auto& t = doc.tracks.front();
        const auto& src = *t.audio;
        const auto shift = (std::int64_t) std::llround (t.offset * rate);
        double worst = 0.0, errorSquares = 0.0;
        std::size_t count = 0;
        for (std::size_t c = 0; c < std::min (src.numChannels(), out.numChannels()); ++c)
            for (std::size_t i = 0; i < out.numFrames(); ++i)
            {
                const auto at = std::int64_t (i) - shift;
                const float original = at >= 0 && at < std::int64_t (src.numFrames()) ? src.channels[c][std::size_t (at)] : 0.0f;
                const double e = double (out.channels[c][i]) - double (original);
                worst = std::max (worst, std::abs (e));
                errorSquares += e * e;
                ++count;
            }
        const double errorRms = count > 0 ? std::sqrt (errorSquares / double (count)) : 0.0;
        row ("Vs. source", worst == 0.0 ? juce::String ("identical")
                                        : "max difference " + db (worst) + " dB, rms difference " + db (errorRms) + " dB");
    }
    return 0;
}

int projectCommand (int argc, char** argv)
{
    const auto args = parseArgs (argc, argv, { "shift", "formant", "modulation", "drift", "stretch", "gain", "algorithm", "quiet" });
    if (args.positional.size() != 2) throw UsageError { "project needs an input and an output file" };
    const auto input = fileArg (args.positional[0]), output = fileArg (args.positional[1]);
    juce::String source;
    auto project = loadOrAnalyse (input, args, source);
    const auto edits = applyEdits (project.state.doc, args);
    const auto start = std::chrono::steady_clock::now();
    const auto result = saveProjectFile (output, project);
    if (result.failed()) throw Failure { result.getErrorMessage() };

    // read it back: a project that cannot be loaded again is worthless
    ProjectData check;
    const auto loaded = loadProjectFile (output, check);
    if (loaded.failed()) throw Failure { "The saved project does not load: " + loaded.getErrorMessage() };
    bool same = check.state.doc.tracks.size() == project.state.doc.tracks.size();
    for (std::size_t i = 0; same && i < check.state.doc.tracks.size(); ++i)
    {
        const auto& a = project.state.doc.tracks[i];
        const auto& b = check.state.doc.tracks[i];
        same = notesEqual (a.notes, b.notes) && (a.audio == nullptr) == (b.audio == nullptr)
               && (a.audio == nullptr || a.audio->channels == b.audio->channels);
    }
    if (! same) throw Failure { "The saved project differs from what was written" };

    std::int64_t rawBytes = 0;
    for (const auto& t : project.state.doc.tracks)
        if (t.audio != nullptr) rawBytes += std::int64_t (t.audio->numFrames() * t.audio->numChannels() * sizeof (float));
    row ("Input", input.getFullPathName());
    row ("Source", source);
    row ("Edits", edits.isEmpty() ? juce::String ("none") : edits);
    row ("Project", output.getFullPathName());
    row ("Size", juce::File::descriptionOfSizeInBytes (output.getSize()) + " (audio as 32 bit float: " + juce::File::descriptionOfSizeInBytes (rawBytes)
                     + "), written in " + juce::String (secondsSince (start), 2) + " s");
    row ("Verified", "loads again with identical audio and notes");
    return 0;
}

int infoCommand (int argc, char** argv)
{
    const auto args = parseArgs (argc, argv, { "notes", "quiet" });
    if (args.positional.size() != 1) throw UsageError { "info needs exactly one project file" };
    const auto file = fileArg (args.positional[0]);
    ProjectData project;
    const auto result = loadProjectFile (file, project);
    if (result.failed()) throw Failure { result.getErrorMessage() };
    const auto& doc = project.state.doc;

    row ("Project", file.getFullPathName());
    row ("File size", juce::File::descriptionOfSizeInBytes (file.getSize()));
    row ("Length", juce::String (doc.endTime(), 3) + " s");
    row ("Tempo", juce::String (doc.tempo.tempos.front().bpm, 2) + " bpm, " + juce::String (doc.tempo.signatures.front().numerator) + "/"
                      + juce::String (doc.tempo.signatures.front().denominator)
                      + (doc.tempo.tempos.size() > 1 ? " (+" + juce::String (int (doc.tempo.tempos.size()) - 1) + " tempo changes)" : juce::String()));
    row ("Scale", scaleName (doc.scale) + ", A4 = " + juce::String (doc.tuning.referenceHz, 1) + " Hz, " + juce::String (doc.tuning.name));
    row ("Chords", juce::String (int (doc.chords.size())));
    row ("Tracks", juce::String (int (doc.tracks.size())));
    for (const auto& t : doc.tracks)
    {
        const auto stats = noteStats (t);
        std::printf ("\nTrack %llu  \"%s\"%s\n", (unsigned long long) t.id, t.name.c_str(), t.id == project.settings.activeTrack ? "  (active)" : "");
        row ("  Audio", t.audio != nullptr ? audioDescription (*t.audio) + ", starts at " + juce::String (t.offset, 3) + " s" : juce::String ("none"));
        row ("  Analysis", t.pitch != nullptr ? juce::String (algorithmName (t.algorithm)) + ", " + juce::String (int (t.pitch->numFrames())) + " frames, hop "
                                                    + juce::String (t.pitch->hopSeconds * 1000.0, 2) + " ms"
                                              : juce::String ("not analysed"));
        row ("  Notes", notesSummary (t, stats) + ", " + juce::String (stats.edited) + " edited");
        row ("  Mix", "gain " + juce::String (t.gainDb, 1) + " dB, pan " + juce::String (t.pan, 2) + (t.mute ? ", muted" : "") + (t.solo ? ", solo" : ""));
        if (const auto it = project.state.extras.find (t.id); it != project.state.extras.end())
        {
            if (it->second.sourceFile.isNotEmpty()) row ("  From", it->second.sourceFile);
            if (! it->second.material.empty())
            {
                juce::StringArray parts;
                for (const auto& m : it->second.material)
                    parts.add (juce::String (t.offset + m.start, 3) + "-" + juce::String (t.offset + m.end, 3) + " s");
                row ("  Transferred", parts.joinIntoString (", "));
            }
        }
        if (args.has ("notes"))
            printNotes (t, args.get ("notes") == "all" ? std::numeric_limits<int>::max() : std::max (0, args.get ("notes").getIntValue()));
    }
    return 0;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2 || juce::String (argv[1]) == "help" || juce::String (argv[1]) == "--help" || juce::String (argv[1]) == "-h")
    {
        std::fputs (usageText, argc < 2 ? stderr : stdout);
        return argc < 2 ? 2 : 0;
    }
    const juce::String command (argv[1]);
    try
    {
        if (command == "analyze" || command == "analyse") return analyzeCommand (argc, argv);
        if (command == "render") return renderCommand (argc, argv);
        if (command == "project") return projectCommand (argc, argv);
        if (command == "info") return infoCommand (argc, argv);
        throw UsageError { "unknown command '" + command + "'" };
    }
    catch (const UsageError& e)
    {
        std::fprintf (stderr, "vibemelo-cli: %s\nRun 'vibemelo-cli help' for usage.\n", e.message.toRawUTF8());
        return 2;
    }
    catch (const Failure& e)
    {
        std::fprintf (stderr, "vibemelo-cli: error: %s\n", e.message.toRawUTF8());
        return 1;
    }
}

// analyzeAudio / measureNote. The pieces live in PitchTracker.cpp, NoteSegmenter.cpp and Onsets.cpp.
#include "Analysis.h"
#include "AnalysisInternal.h"
#include <algorithm>
#include <cmath>

namespace vm
{
using namespace analysis;

namespace
{
    Note makeNote (NoteKind kind, double start, double end)
    {
        Note n;
        n.kind = kind;
        n.srcStart = n.start = start;
        n.srcEnd = n.end = end;
        return n;
    }

    /** Percussive: every onset starts a Noise note that runs to the next onset. */
    bool analysePercussive (const std::vector<float>& mono, const AudioData& audio, const PitchTrack& pt, std::vector<Note>& notes, const Progress& progress)
    {
        OnsetEnvelope env;
        if (! onsetStrength (mono, audio.sampleRate, hopSamples (audio.sampleRate), env, progress)) return false;
        auto onsets = pickOnsets (env);
        const double duration = audio.duration();

        // start each note a few milliseconds early so the transient is not cut
        for (auto& t : onsets) t = std::max (0.0, t - 0.004);

        // sound before the first hit gets a note of its own
        const double firstOnset = onsets.empty() ? duration : onsets.front();
        if (firstOnset > 0.05)
        {
            const float peak = pt.rms.empty() ? 0.0f : *std::max_element (pt.rms.begin(), pt.rms.end());
            const auto frames = std::min (pt.numFrames(), (std::size_t) (std::max (0.0, firstOnset - 0.03) / pt.hopSeconds));
            float lead = 0.0f;
            for (std::size_t i = 0; i < frames; ++i) lead = std::max (lead, pt.rms[i]);
            if (lead > std::max (1.0e-5f, 0.01f * peak)) onsets.insert (onsets.begin(), 0.0);
        }
        for (std::size_t i = 0; i < onsets.size(); ++i)
        {
            const double end = i + 1 < onsets.size() ? onsets[i + 1] : duration;
            if (end - onsets[i] > 1.0e-4) notes.push_back (makeNote (NoteKind::Noise, onsets[i], end));
        }
        return true;
    }

    /** Universal: no note detection, the material is cut into chunks of about a bar. */
    void analyseUniversal (const AudioData& audio, std::vector<Note>& notes)
    {
        constexpr double chunk = 2.0;
        const double duration = audio.duration();
        const auto count = std::max<long> (1, std::lround (duration / chunk));
        for (long i = 0; i < count; ++i)
        {
            const double a = double (i) * chunk, b = i + 1 == count ? duration : double (i + 1) * chunk;
            if (b > a) notes.push_back (makeNote (NoteKind::Noise, a, b));
        }
    }
}

AnalysisResult analyzeAudio (const AudioData& audio, const AnalysisOptions& options, const ProgressFn& progressFn)
{
    AnalysisResult result;
    auto pt = std::make_shared<PitchTrack>();
    result.pitch = pt;

    const Progress progress { progressFn };
    if (audio.numFrames() == 0 || audio.sampleRate <= 0.0)
    {
        pt->hopSeconds = audio.sampleRate > 0.0 ? double (hopSamples (audio.sampleRate)) / audio.sampleRate : 256.0 / 44100.0;
        return result;
    }
    if (! progress (0.0f)) { result.cancelled = true; pt->hopSeconds = double (hopSamples (audio.sampleRate)) / audio.sampleRate; return result; }

    const auto mono = mixToMono (audio);
    initPitchTrack (*pt, mono, audio.sampleRate);

    bool ok = true;
    switch (options.algorithm)
    {
        case Algorithm::Melodic:
            ok = trackPitch (mono, audio.sampleRate, options, *pt, progress.sub (0.0f, 0.92f));
            if (ok)
            {
                result.notes = segmentMelodic (*pt, audio.duration(), options.detectSibilants);
                ok = progress (0.96f);
            }
            break;
        case Algorithm::Percussive:
            ok = analysePercussive (mono, audio, *pt, result.notes, progress.sub (0.0f, 0.95f));
            break;
        case Algorithm::Universal:
            analyseUniversal (audio, result.notes);
            break;
    }

    if (! ok)
    {
        // cancelled: keep a consistent (unpitched) track, no notes
        std::fill (pt->midi.begin(), pt->midi.end(), 0.0f);
        std::fill (pt->voiced.begin(), pt->voiced.end(), 0.0f);
        result.notes.clear();
        result.cancelled = true;
        return result;
    }

    for (auto& n : result.notes) measureNote (audio, *pt, n);
    if (! progress (1.0f)) result.cancelled = true; // everything is done; the result stays complete
    return result;
}

void measureNote (const AudioData& audio, const PitchTrack& pt, Note& note)
{
    // level, over all channels
    const auto frames = (long) audio.numFrames();
    const long a = std::clamp ((long) std::llround (note.srcStart * audio.sampleRate), 0L, frames);
    const long b = std::clamp ((long) std::llround (note.srcEnd * audio.sampleRate), a, frames);
    double sum = 0.0;
    float peak = 0.0f;
    std::size_t count = 0;
    for (const auto& ch : audio.channels)
    {
        const long end = std::min (b, (long) ch.size());
        for (long i = a; i < end; ++i)
        {
            const float s = ch[(std::size_t) i];
            sum += double (s) * double (s);
            peak = std::max (peak, std::abs (s));
        }
        count += (std::size_t) std::max (0L, end - a);
    }
    note.detectedRms = count > 0 ? float (std::sqrt (sum / double (count))) : 0.0f;
    note.detectedPeak = peak;

    // pitch
    if (note.kind != NoteKind::Pitched)
    {
        note.detectedPitch = 0.0f;
        return;
    }
    if (pt.hopSeconds <= 0.0 || pt.midi.empty() || note.srcEnd <= note.srcStart) return;
    const long first = (long) std::ceil (note.srcStart / pt.hopSeconds - 1.0e-9);
    const long last = (long) std::floor (note.srcEnd / pt.hopSeconds - 1.0e-9);
    const float centre = pitchCentre (pt, first, std::max (first, last));
    if (centre > 0.0f) note.detectedPitch = centre; // no voiced frame in the slice: keep what the note had
}
} // namespace vm

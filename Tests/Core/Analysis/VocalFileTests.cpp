// Runs the melodic analysis on a real vocal recording (skipped when the file is not there) and checks
// that the result looks like singing. Set VIBEMELO_DUMP=<prefix> to write <prefix>_frames.csv / _notes.csv.
#include "AnalysisTestHelpers.h"
#include "TestKit.h"
#include <algorithm>
#include <chrono>

using namespace vm;

VM_TEST ("real vocal: melodic analysis is plausible and fast")
{
    AudioData audio;
    if (! vmtest::readWav (vmtest::vocalPath(), audio))
    {
        std::printf ("  (skipped: no vocal recording found)\n");
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const auto r = analyzeAudio (audio);
    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    const auto& pt = *r.pitch;
    const double dur = audio.duration();

    std::size_t voicedFrames = 0, flips = 0, bigJumps = 0;
    for (std::size_t i = 0; i < pt.numFrames(); ++i)
    {
        voicedFrames += pt.midi[i] > 0.0f;
        if (i > 0 && (pt.midi[i] > 0.0f) != (pt.midi[i - 1] > 0.0f)) ++flips;
        if (i > 0 && pt.midi[i] > 0.0f && pt.midi[i - 1] > 0.0f && std::abs (pt.midi[i] - pt.midi[i - 1]) > 5.0f) ++bigJumps;
    }
    const double voicedSeconds = double (voicedFrames) * pt.hopSeconds;

    std::size_t pitched = 0, sibilants = 0, shortNotes = 0;
    double pitchedSeconds = 0.0, voicedCovered = 0.0, offScale = 0.0;
    std::vector<double> durations, durationsUnsorted, centres;
    double pcHist[12] = {};
    int hist[6] = {};
    for (std::size_t k = 0; k < r.notes.size(); ++k)
    {
        const auto& n = r.notes[k];
        CHECK (n.srcEnd > n.srcStart);
        CHECK (n.start == n.srcStart && n.end == n.srcEnd && n.id == 0);
        if (k > 0) CHECK (n.srcStart >= r.notes[k - 1].srcEnd - 1.0e-9);
        if (n.kind != NoteKind::Pitched) { ++sibilants; CHECK (n.detectedPitch == 0.0f); continue; }
        ++pitched;
        const double d = n.srcDuration();
        pitchedSeconds += d;
        durations.push_back (d);
        shortNotes += d < 0.055;
        ++hist[d < 0.1 ? 0 : d < 0.2 ? 1 : d < 0.4 ? 2 : d < 0.8 ? 3 : d < 1.6 ? 4 : 5];
        centres.push_back (n.detectedPitch);
        for (auto i = (std::size_t) std::ceil (n.srcStart / pt.hopSeconds); i < pt.numFrames() && double (i) * pt.hopSeconds < n.srcEnd; ++i)
            voicedCovered += pt.midi[i] > 0.0f ? pt.hopSeconds : 0.0;
    }
    durationsUnsorted = durations;
    std::sort (durations.begin(), durations.end());

    Track track;
    track.notes = r.notes;
    const auto key = detectKey ({ &track });
    for (std::size_t k = 0; k < centres.size(); ++k)
    {
        const double p = centres[k] - key.tuningOffsetCents / 100.0;
        pcHist[((int) std::lround (p)) % 12] += durationsUnsorted[k];
        offScale += std::abs (p - std::round (p)) * durationsUnsorted[k];
    }
    double inKey = 0.0;
    for (const auto& n : r.notes)
        if (n.kind == NoteKind::Pitched)
        {
            const int degree = (((int) std::lround (n.detectedPitch - key.tuningOffsetCents / 100.0f)) - key.scale.tonic + 120) % 12;
            for (float c : key.scale.degreeCents)
                if ((int) std::lround (c / 100.0f) == degree) inKey += n.srcDuration();
        }

    std::printf ("  %.1f s analysed in %.3f s = %.0fx realtime\n", dur, seconds, dur / seconds);
    std::printf ("  voiced %.1f s (%.0f%%), voiced/unvoiced flips %.1f per s, frame jumps > 5 st: %zu\n",
                 voicedSeconds, 100.0 * voicedSeconds / dur, double (flips) / dur, bigJumps);
    std::printf ("  notes: %zu pitched (%.2f per s of audio, %.2f per voiced s), %zu sibilant\n",
                 pitched, double (pitched) / dur, double (pitched) / voicedSeconds, sibilants);
    std::printf ("  durations: median %.0f ms, <100 ms %d, 100-200 %d, 200-400 %d, 400-800 %d, 0.8-1.6 s %d, longer %d; under 55 ms: %zu\n",
                 durations.empty() ? 0.0 : 1000.0 * durations[durations.size() / 2], hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], shortNotes);
    std::printf ("  voiced audio inside pitched notes: %.1f%%; mean distance of note centres from the (offset) semitone grid: %.0f cents\n",
                 100.0 * voicedCovered / voicedSeconds, 100.0 * offScale / pitchedSeconds);
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    std::printf ("  pitch classes (%% of sung time):");
    for (int i = 0; i < 12; ++i) std::printf (" %s %.0f", names[i], 100.0 * pcHist[i] / pitchedSeconds);
    std::printf ("\n  key: %s %s (confidence %.2f, take is %+.0f cents off 440 Hz tuning), %.0f%% of sung time in key\n", names[key.scale.tonic],
                 key.scale.name.c_str(), key.confidence, key.tuningOffsetCents, 100.0 * inKey / pitchedSeconds);

    CHECK (! r.cancelled);
    CHECK (dur / seconds > 20.0);
    CHECK (pitched > 0);
    CHECK (shortNotes == 0);
    CHECK (voicedCovered / voicedSeconds > 0.97);
    CHECK (bigJumps <= 2);
    CHECK (double (pitched) / voicedSeconds > 1.0 && double (pitched) / voicedSeconds < 6.0);
    CHECK (inKey / pitchedSeconds > 0.6); // a bluesy take: the thirds and sevenths wander
    CHECK (key.confidence > 0.0f);

    if (const char* prefix = std::getenv ("VIBEMELO_DUMP"))
    {
        if (std::FILE* f = std::fopen ((std::string (prefix) + "_frames.csv").c_str(), "w"))
        {
            for (std::size_t i = 0; i < pt.numFrames(); ++i)
                std::fprintf (f, "%.5f,%.4f,%.3f,%.6f,%.3f\n", double (i) * pt.hopSeconds, pt.midi[i], pt.voiced[i], pt.rms[i], pt.sibilance[i]);
            std::fclose (f);
        }
        if (std::FILE* f = std::fopen ((std::string (prefix) + "_notes.csv").c_str(), "w"))
        {
            for (const auto& n : r.notes)
                std::fprintf (f, "%d,%.4f,%.4f,%.3f,%.5f,%.5f\n", (int) n.kind, n.srcStart, n.srcEnd, n.detectedPitch, n.detectedRms, n.detectedPeak);
            std::fclose (f);
        }
    }
}

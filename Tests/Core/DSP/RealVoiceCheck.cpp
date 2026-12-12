// Manual check on a real recording. Skipped unless VM_DSP_VOCAL points at a WAV file:
//
//   scripts/linux/run.sh env VM_DSP_VOCAL=$HOME/.cache/vibemelo/testdata/vocal.wav build-linux/vm_test_dsp "real voice"
//
// Optional: VM_DSP_VOCAL_START (seconds, default 0), VM_DSP_VOCAL_LENGTH (default 25), VM_DSP_OUT (default "out").
// The real analysis lives elsewhere; a rough tracker in here makes the PitchTrack and coarse notes, which is
// a fair stand-in for "imperfect analysis". Renders a set of edits to <out>/rv_*.wav for listening and for
// inspection with sox / numpy, and prints timings.
#include "Core/DSP/SourceAnalysis.h"
#include "DspTestUtil.h"
#include "TestKit.h"
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

using namespace vm;
using namespace dsptest;

namespace
{
bool readWav (const std::string& path, AudioData& audio)
{
    std::ifstream in (path, std::ios::binary);
    if (! in) return false;
    std::vector<unsigned char> d ((std::istreambuf_iterator<char> (in)), std::istreambuf_iterator<char>());
    if (d.size() < 44 || std::memcmp (d.data(), "RIFF", 4) != 0 || std::memcmp (d.data() + 8, "WAVE", 4) != 0) return false;
    const auto u16 = [&] (std::size_t o) { return (unsigned) d[o] | ((unsigned) d[o + 1] << 8); };
    const auto u32 = [&] (std::size_t o) { return (std::uint32_t) u16 (o) | ((std::uint32_t) u16 (o + 2) << 16); };
    unsigned format = 0, channels = 0, bits = 0;
    std::size_t pos = 12;
    while (pos + 8 <= d.size())
    {
        const std::size_t size = u32 (pos + 4), body = pos + 8;
        if (std::memcmp (d.data() + pos, "fmt ", 4) == 0)
        {
            format = u16 (body);
            channels = u16 (body + 2);
            audio.sampleRate = double (u32 (body + 4));
            bits = u16 (body + 14);
            if (format == 0xfffe && size >= 26) format = u16 (body + 24);
        }
        else if (std::memcmp (d.data() + pos, "data", 4) == 0 && channels > 0 && bits >= 8)
        {
            const std::size_t bytes = bits / 8, frames = std::min (size, d.size() - body) / (bytes * channels);
            audio.channels.assign (channels, std::vector<float> (frames));
            for (std::size_t i = 0; i < frames; ++i)
                for (unsigned c = 0; c < channels; ++c)
                {
                    const unsigned char* s = d.data() + body + (i * channels + c) * bytes;
                    float v = 0.0f;
                    if (format == 3 && bytes == 4) std::memcpy (&v, s, 4);
                    else if (bytes == 2) v = float ((std::int16_t) (s[0] | (s[1] << 8))) / 32768.0f;
                    else if (bytes == 3) v = float ((std::int32_t) ((std::uint32_t) s[0] << 8 | (std::uint32_t) s[1] << 16 | (std::uint32_t) s[2] << 24) >> 8) / 8388608.0f;
                    else if (bytes == 4) v = float ((std::int32_t) ((std::uint32_t) s[0] | (std::uint32_t) s[1] << 8 | (std::uint32_t) s[2] << 16 | (std::uint32_t) s[3] << 24)) / 2147483648.0f;
                    audio.channels[c][i] = v;
                }
            return true;
        }
        pos = body + size + (size & 1);
    }
    return false;
}

void writeWav (const std::string& path, const std::vector<std::vector<float>>& ch, double rate)
{
    std::ofstream out (path, std::ios::binary);
    const std::uint32_t frames = ch.empty() ? 0 : (std::uint32_t) ch[0].size(), channels = (std::uint32_t) ch.size();
    const std::uint32_t dataBytes = frames * channels * 3;
    const auto put32 = [&] (std::uint32_t v) { out.write ((const char*) &v, 4); };
    const auto put16 = [&] (std::uint16_t v) { out.write ((const char*) &v, 2); };
    out.write ("RIFF", 4);
    put32 (36 + dataBytes);
    out.write ("WAVEfmt ", 8);
    put32 (16);
    put16 (1);
    put16 ((std::uint16_t) channels);
    put32 ((std::uint32_t) rate);
    put32 ((std::uint32_t) rate * channels * 3);
    put16 ((std::uint16_t) (channels * 3));
    put16 (24);
    out.write ("data", 4);
    put32 (dataBytes);
    for (std::uint32_t i = 0; i < frames; ++i)
        for (std::uint32_t c = 0; c < channels; ++c)
        {
            const auto v = (std::int32_t) std::lround (std::clamp (ch[c][i], -1.0f, 1.0f) * 8388607.0f);
            out.write ((const char*) &v, 3); // little endian hosts only; this is a manual tool
        }
}

/** Rough autocorrelation pitch tracker: 5 ms hop, 70..600 Hz. */
PitchTrack roughTrack (const AudioData& audio)
{
    const double fs = audio.sampleRate;
    const auto n = audio.numFrames();
    const int dec = std::max (1, (int) std::lround (fs / 11025.0));
    const double fd = fs / dec;
    std::vector<float> x (n / (std::size_t) dec);
    for (std::size_t i = 0; i < x.size(); ++i)
    {
        double v = 0.0;
        for (int k = 0; k < dec; ++k)
            for (const auto& c : audio.channels) v += c[i * (std::size_t) dec + (std::size_t) k];
        x[i] = float (v / double (dec * (int) audio.numChannels()));
    }
    PitchTrack pt;
    pt.hopSeconds = 0.005;
    const auto frames = (std::size_t) (double (n) / fs / pt.hopSeconds);
    const int win = (int) std::lround (0.03 * fd), lagLo = (int) (fd / 600.0), lagHi = (int) (fd / 70.0);
    double peakRms = 0.0;
    std::vector<double> lags (frames, 0.0);
    for (std::size_t f = 0; f < frames; ++f)
    {
        const long c = (long) std::llround (double (f) * pt.hopSeconds * fd);
        const long a = c - (win + lagHi) / 2;
        float midi = 0.0f, conf = 0.0f;
        double rms = 0.0;
        if (a >= 0 && a + win + lagHi < (long) x.size())
        {
            double xx = 0.0;
            for (int i = 0; i < win; ++i) xx += double (x[(std::size_t) (a + i)]) * x[(std::size_t) (a + i)];
            rms = std::sqrt (xx / win);
            std::vector<double> v ((std::size_t) (lagHi - lagLo + 1), 0.0);
            for (int l = lagLo; l <= lagHi; ++l)
            {
                double xy = 0.0, yy = 0.0;
                for (int i = 0; i < win; ++i)
                {
                    xy += double (x[(std::size_t) (a + i)]) * x[(std::size_t) (a + i + l)];
                    yy += double (x[(std::size_t) (a + i + l)]) * x[(std::size_t) (a + i + l)];
                }
                v[(std::size_t) (l - lagLo)] = xy / std::sqrt (xx * yy + 1.0e-12);
            }
            const double top = *std::max_element (v.begin(), v.end());
            for (std::size_t i = 1; i + 1 < v.size(); ++i)
                if (v[i] >= 0.85 * top && v[i] >= v[i - 1] && v[i] >= v[i + 1])
                {
                    const double den = v[i - 1] - 2.0 * v[i] + v[i + 1];
                    const double lag = double (lagLo) + double (i) + (den < 0.0 ? 0.5 * (v[i - 1] - v[i + 1]) / den : 0.0);
                    conf = float (v[i]);
                    lags[f] = lag;
                    midi = float (hzToMidi (fd / lag));
                    break;
                }
        }
        peakRms = std::max (peakRms, rms);
        pt.midi.push_back (midi);
        pt.voiced.push_back (conf);
        pt.rms.push_back (float (rms));
        pt.sibilance.push_back (0.0f);
    }
    for (std::size_t f = 0; f < frames; ++f)
        if (pt.voiced[f] < 0.6f || pt.rms[f] < 0.01 * peakRms) pt.midi[f] = 0.0f;
    return pt;
}

/** Coarse notes covering the whole excerpt: pitched notes where the track is voiced (split where the
    pitch settles on another semitone), unpitched notes for everything in between. */
std::vector<Note> roughNotes (const PitchTrack& pt, double duration)
{
    std::vector<Note> notes;
    const auto frames = pt.midi.size();
    NoteId id = 1;
    const auto add = [&] (std::size_t a, std::size_t b, NoteKind kind) // frames [a, b)
    {
        if (b <= a) return;
        Note n;
        n.id = id++;
        n.kind = kind;
        n.srcStart = n.start = notes.empty() ? 0.0 : notes.back().srcEnd;
        n.srcEnd = n.end = b >= frames ? duration : (double (b) - 0.5) * pt.hopSeconds;
        if (kind == NoteKind::Pitched)
        {
            std::vector<float> m;
            for (std::size_t i = a; i < b; ++i)
                if (pt.midi[i] > 0.0f) m.push_back (pt.midi[i]);
            std::sort (m.begin(), m.end());
            n.detectedPitch = m.empty() ? 60.0f : m[m.size() / 2];
        }
        if (n.srcEnd > n.srcStart + 1.0e-4) notes.push_back (n);
    };
    std::size_t f = 0;
    while (f < frames)
    {
        std::size_t e = f;
        const bool v = pt.midi[f] > 0.0f;
        while (e < frames && (pt.midi[e] > 0.0f) == v) ++e;
        if (v && e - f < 12) // too short to be a note: part of the unpitched material around it
        {
            f = e;
            continue;
        }
        if (! v)
        {
            // extend over voiced blips
            std::size_t g = e;
            for (;;)
            {
                std::size_t h = g;
                while (h < frames && pt.midi[h] > 0.0f) ++h;
                if (h == g || h - g >= 12) break;
                g = h;
                while (g < frames && pt.midi[g] <= 0.0f) ++g;
            }
            e = g;
            add (f, e, NoteKind::Sibilant);
            f = e;
            continue;
        }
        // split a voiced run where the 60 ms median moves to another semitone for good
        std::size_t start = f;
        const auto semitoneAt = [&] (std::size_t i)
        {
            std::vector<float> m;
            for (std::size_t k = i >= 6 ? i - 6 : 0; k < std::min (e, i + 7); ++k)
                if (k >= f) m.push_back (pt.midi[k]);
            std::sort (m.begin(), m.end());
            return (int) std::lround (m[m.size() / 2]);
        };
        int current = semitoneAt (f);
        for (std::size_t i = f + 1; i < e; ++i)
        {
            const int s = semitoneAt (i);
            if (s != current && i - start >= 24 && e - i >= 24)
            {
                bool stays = true;
                for (std::size_t k = i; k < std::min (e, i + 16); ++k) stays = stays && semitoneAt (k) == s;
                if (stays)
                {
                    add (start, i, NoteKind::Pitched);
                    start = i;
                    current = s;
                }
            }
        }
        add (start, e, NoteKind::Pitched);
        f = e;
    }
    if (! notes.empty()) notes.back().srcEnd = notes.back().end = duration;
    return notes;
}

double env (const char* name, double fallback)
{
    const char* v = std::getenv (name);
    return v != nullptr ? std::atof (v) : fallback;
}
} // namespace

VM_TEST ("real voice (manual, needs VM_DSP_VOCAL)")
{
    const char* path = std::getenv ("VM_DSP_VOCAL");
    if (path == nullptr)
    {
        std::printf ("    skipped\n");
        return;
    }
    AudioData file;
    CHECK (readWav (path, file));
    if (file.numFrames() == 0) return;
    const double fs = file.sampleRate;
    const double from = env ("VM_DSP_VOCAL_START", 0.0), length = env ("VM_DSP_VOCAL_LENGTH", 25.0);
    const std::string outDir = std::getenv ("VM_DSP_OUT") != nullptr ? std::getenv ("VM_DSP_OUT") : "out";

    Fixture f;
    f.audio->sampleRate = fs;
    const auto a = std::min (file.numFrames(), (std::size_t) (from * fs)), b = std::min (file.numFrames(), a + (std::size_t) (length * fs));
    for (const auto& c : file.channels) f.audio->channels.emplace_back (c.begin() + (long) a, c.begin() + (long) b);
    const double dur = f.audio->duration();

    *f.pitch = roughTrack (*f.audio);
    const auto base = roughNotes (*f.pitch, dur);
    std::size_t pitched = 0, voicedFrames = 0;
    for (const auto& n : base) pitched += n.kind == NoteKind::Pitched ? 1 : 0;
    for (float m : f.pitch->midi) voicedFrames += m > 0.0f ? 1 : 0;
    std::printf ("    %.1f s, %zu channel(s), %.0f Hz; rough analysis: %zu notes (%zu pitched), %.0f%% of frames voiced\n", dur,
                 f.audio->numChannels(), fs, base.size(), pitched, 100.0 * double (voicedFrames) / double (f.pitch->midi.size()));

    auto t0 = std::chrono::steady_clock::now();
    f.prepare();
    const double prepareTime = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    std::printf ("    prepareSource: %.0fx realtime\n", dur / prepareTime);

    // the analysis, for the inspection scripts: one line per note and per pitch frame
    {
        std::ofstream notesOut (outDir + "/rv_notes.txt");
        for (const auto& n : base) notesOut << n.srcStart << ' ' << n.srcEnd << ' ' << (n.kind == NoteKind::Pitched ? 1 : 0) << ' ' << n.detectedPitch << '\n';
        std::ofstream marksOut (outDir + "/rv_marks.txt");
        marksOut.precision (10);
        for (std::size_t i = 0; i < f.prepared->marks.size(); ++i) marksOut << f.prepared->marks[i] / fs << ' ' << (int) f.prepared->markKind[i] << '\n';
        std::ofstream pitchOut (outDir + "/rv_pitch.txt");
        for (std::size_t i = 0; i < f.pitch->midi.size(); ++i) pitchOut << double (i) * f.pitch->hopSeconds << ' ' << f.pitch->midi[i] << '\n';
    }

    const auto run = [&] (const char* name, double renderDur, const std::function<void (std::vector<Note>&)>& edit)
    {
        f.notes = base;
        edit (f.notes);
        const auto start = std::chrono::steady_clock::now();
        const auto out = f.render (0.0, renderDur);
        const double took = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
        writeWav (outDir + "/rv_" + name + ".wav", out, fs);
        double peak = 0.0;
        for (float v : out[0]) peak = std::max (peak, (double) std::abs (v));
        std::printf ("    %-10s %5.0fx realtime, peak %.3f, largest step %.3f (source %.3f)\n", name, renderDur / took, peak, maxJump (out[0]), maxJump (f.src()));
        return out;
    };
    const auto scaleTime = [] (std::vector<Note>& notes, double k)
    {
        for (auto& n : notes)
        {
            n.start *= k;
            n.end *= k;
        }
    };

    const auto same = run ("source", dur, [] (std::vector<Note>&) {});
    CHECK (maxDiff (same[0], f.src()) == 0.0);

    run ("up3", dur, [] (std::vector<Note>& notes) { for (auto& n : notes) n.pitchShift = 3.0f; });
    run ("down4", dur, [] (std::vector<Note>& notes) { for (auto& n : notes) n.pitchShift = -4.0f; });
    run ("up7", dur, [] (std::vector<Note>& notes) { for (auto& n : notes) n.pitchShift = 7.0f; });
    run ("tuned", dur, [] (std::vector<Note>& notes)
    {
        for (auto& n : notes) // snap to the semitone, flatten drift, halve the vibrato
        {
            n.pitchShift = std::round (n.detectedPitch) - n.detectedPitch;
            n.pitchDrift = 0.0f;
            n.pitchModulation = 0.5f;
        }
    });
    run ("flat", dur, [] (std::vector<Note>& notes)
    {
        for (auto& n : notes)
        {
            n.pitchDrift = 0.0f;
            n.pitchModulation = 0.0f;
        }
    });
    run ("formant_up3", dur, [] (std::vector<Note>& notes) { for (auto& n : notes) n.formantShift = 3.0f; });
    run ("formant_dn3", dur, [] (std::vector<Note>& notes) { for (auto& n : notes) n.formantShift = -3.0f; });
    run ("slow15", dur * 1.5, [&] (std::vector<Note>& notes) { scaleTime (notes, 1.5); });
    run ("slow20", dur * 2.0, [&] (std::vector<Note>& notes) { scaleTime (notes, 2.0); });
    run ("fast07", dur * 0.7, [&] (std::vector<Note>& notes) { scaleTime (notes, 0.7); });
    run ("mixed", dur, [] (std::vector<Note>& notes)
    {
        // what an editing session looks like: some notes retuned, some left alone, some retimed against their neighbour
        int k = 0;
        for (std::size_t i = 0; i < notes.size(); ++i)
        {
            auto& n = notes[i];
            if (n.kind != NoteKind::Pitched) continue;
            switch (k++ % 4)
            {
                case 0: n.pitchShift = 2.0f; break;
                case 1: break;
                case 2: n.pitchShift = -2.0f; n.pitchModulation = 0.3f; break;
                default:
                    if (i + 1 < notes.size() && n.duration() > 0.2 && notes[i + 1].duration() > 0.2)
                    {
                        const double move = 0.3 * std::min (n.duration(), notes[i + 1].duration());
                        n.end += move; // this note longer, the next one shorter
                        notes[i + 1].start += move;
                    }
                    break;
            }
        }
    });
}

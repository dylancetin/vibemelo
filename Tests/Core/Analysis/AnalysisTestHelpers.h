// Signal synthesis and a tiny WAV reader for the analysis tests.
#pragma once
#include "Core/Analysis/Analysis.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace vmtest
{
constexpr double kPi = 3.14159265358979323846;

/** Builds a mono test signal out of sung-like harmonic tones and noise bursts. */
struct Synth
{
    double sampleRate = 44100.0;
    std::vector<float> samples;
    std::uint32_t seed = 12345u;

    explicit Synth (double seconds, double sr = 44100.0) : sampleRate (sr), samples ((std::size_t) (seconds * sr), 0.0f) {}

    float noise()
    {
        seed = seed * 1664525u + 1013904223u;
        return float ((seed >> 8) & 0xffff) / 32768.0f - 1.0f;
    }

    /** Harmonic tone whose pitch (fractional MIDI) is a function of the time since its start. */
    /** Relative amplitudes of the partials; empty = 1/h (voice-like). */
    std::vector<double> partials;

    void tone (double start, double duration, const std::function<double (double)>& midiAt, float amp = 0.3f,
               int harmonics = 12, double fade = 0.01)
    {
        const auto a = (long) (start * sampleRate), n = (long) (duration * sampleRate);
        double phase = 0.0;
        for (long i = 0; i < n && a + i < (long) samples.size(); ++i)
        {
            const double t = double (i) / sampleRate;
            const double hz = vm::midiToHz (midiAt (t));
            phase += 2.0 * kPi * hz / sampleRate;
            double s = 0.0;
            for (int h = 1; h <= harmonics && hz * h < 0.45 * sampleRate; ++h)
                s += std::sin (phase * h) * (partials.empty() ? 1.0 / double (h) : (h <= (int) partials.size() ? partials[(std::size_t) h - 1] : 0.0));
            const double env = std::min ({ 1.0, t / fade, (duration - t) / fade });
            if (a + i >= 0) samples[(std::size_t) (a + i)] += float (amp * 0.6 * env * s);
        }
    }
    void tone (double start, double duration, double midi, float amp = 0.3f, int harmonics = 12)
    {
        tone (start, duration, [midi] (double) { return midi; }, amp, harmonics);
    }

    /** White noise burst (bright, like an "s"). */
    void noiseBurst (double start, double duration, float amp = 0.1f)
    {
        const auto a = (long) (start * sampleRate), n = (long) (duration * sampleRate);
        float prev = 0.0f;
        for (long i = 0; i < n && a + i < (long) samples.size(); ++i)
        {
            const double t = double (i) / sampleRate;
            const double env = std::min ({ 1.0, t / 0.005, (duration - t) / 0.005 });
            const float w = noise();
            samples[(std::size_t) (a + i)] += float (amp * env) * (w - 0.7f * prev); // tilt towards high frequencies
            prev = w;
        }
    }

    /** Short decaying noise hit (drum-like) or click. */
    void hit (double start, float amp = 0.5f, double decay = 0.03)
    {
        const auto a = (long) (start * sampleRate), n = (long) (decay * 6.0 * sampleRate);
        for (long i = 0; i < n && a + i < (long) samples.size(); ++i)
            samples[(std::size_t) (a + i)] += amp * noise() * float (std::exp (-double (i) / (decay * sampleRate)));
    }

    vm::AudioData audio() const
    {
        vm::AudioData d;
        d.sampleRate = sampleRate;
        d.channels.push_back (samples);
        return d;
    }
};

inline std::vector<vm::Note> notesOfKind (const vm::AnalysisResult& r, vm::NoteKind kind)
{
    std::vector<vm::Note> out;
    for (const auto& n : r.notes)
        if (n.kind == kind) out.push_back (n);
    return out;
}

/** Number of voiced <-> unvoiced changes of the pitch track between two times. */
inline int voicingFlips (const vm::PitchTrack& pt, double from, double to)
{
    int flips = 0;
    for (std::size_t i = 1; i < pt.numFrames(); ++i)
    {
        const double t = double (i) * pt.hopSeconds;
        if (t > from && t < to && (pt.midi[i] > 0.0f) != (pt.midi[i - 1] > 0.0f)) ++flips;
    }
    return flips;
}

/** Reads PCM 16/24/32-bit or 32-bit float WAV. Returns false if the file is missing or unsupported. */
inline bool readWav (const std::string& path, vm::AudioData& out)
{
    std::FILE* f = std::fopen (path.c_str(), "rb");
    if (f == nullptr) return false;
    std::vector<unsigned char> bytes;
    unsigned char buf[65536];
    for (std::size_t got; (got = std::fread (buf, 1, sizeof (buf), f)) > 0;) bytes.insert (bytes.end(), buf, buf + got);
    std::fclose (f);
    const auto u32 = [&] (std::size_t p) { return std::uint32_t (bytes[p]) | std::uint32_t (bytes[p + 1]) << 8 | std::uint32_t (bytes[p + 2]) << 16 | std::uint32_t (bytes[p + 3]) << 24; };
    const auto u16 = [&] (std::size_t p) { return std::uint16_t (bytes[p] | bytes[p + 1] << 8); };
    if (bytes.size() < 12 || std::memcmp (bytes.data(), "RIFF", 4) != 0 || std::memcmp (bytes.data() + 8, "WAVE", 4) != 0) return false;

    int format = 0, channels = 0, bits = 0;
    std::size_t pos = 12;
    while (pos + 8 <= bytes.size())
    {
        const std::size_t size = u32 (pos + 4), body = pos + 8;
        if (std::memcmp (bytes.data() + pos, "fmt ", 4) == 0 && body + 16 <= bytes.size())
        {
            format = u16 (body);
            channels = u16 (body + 2);
            out.sampleRate = double (u32 (body + 4));
            bits = u16 (body + 14);
            if (format == 0xfffe && body + 26 <= bytes.size()) format = u16 (body + 24);
        }
        else if (std::memcmp (bytes.data() + pos, "data", 4) == 0)
        {
            if (channels <= 0 || (format != 1 && format != 3)) return false;
            const std::size_t bytesPer = (std::size_t) bits / 8;
            const std::size_t frames = std::min (size, bytes.size() - body) / (bytesPer * (std::size_t) channels);
            out.channels.assign ((std::size_t) channels, std::vector<float> (frames));
            for (std::size_t i = 0; i < frames; ++i)
                for (int c = 0; c < channels; ++c)
                {
                    const unsigned char* p = bytes.data() + body + (i * (std::size_t) channels + (std::size_t) c) * bytesPer;
                    float v = 0.0f;
                    if (format == 3 && bits == 32) std::memcpy (&v, p, 4);
                    else if (bits == 16) v = float (std::int16_t (p[0] | p[1] << 8)) / 32768.0f;
                    else if (bits == 24) v = float ((std::int32_t) ((std::uint32_t (p[0]) << 8 | std::uint32_t (p[1]) << 16 | std::uint32_t (p[2]) << 24)) >> 8) / 8388608.0f;
                    else if (bits == 32) { std::int32_t s; std::memcpy (&s, p, 4); v = float (double (s) / 2147483648.0); }
                    else return false;
                    out.channels[(std::size_t) c][i] = v;
                }
            return true;
        }
        pos = body + size + (size & 1);
    }
    return false;
}

/** Path of the real vocal test recording ("" if there is none). The build container sets TOOL to ~/.cache/vibemelo. */
inline std::string vocalPath()
{
    std::vector<std::string> candidates;
    if (const char* p = std::getenv ("VIBEMELO_TEST_VOCAL")) candidates.push_back (p);
    if (const char* tool = std::getenv ("TOOL")) candidates.push_back (std::string (tool) + "/testdata/vocal.wav");
    if (const char* home = std::getenv ("HOME")) candidates.push_back (std::string (home) + "/.cache/vibemelo/testdata/vocal.wav");
    for (const auto& c : candidates)
        if (std::FILE* f = std::fopen (c.c_str(), "rb"))
        {
            std::fclose (f);
            return c;
        }
    return {};
}
} // namespace vmtest

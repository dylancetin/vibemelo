// Test-only helpers for the resynthesis tests: a voice-like signal generator with a known pitch and
// spectral envelope, and measurements (pitch, harmonic amplitudes, harmonic-to-noise ratio).
#pragma once
#include "Core/DSP/Renderer.h"
#include "Core/Model/Types.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <functional>
#include <vector>

namespace dsptest
{
constexpr double pi = 3.14159265358979323846;

/** Spectral envelope of the test voice: three formants on a gentle tilt. */
inline double envelopeAt (double hz)
{
    const auto res = [hz] (double f, double q)
    {
        const double x = hz / f;
        return 1.0 / std::sqrt ((1.0 - x * x) * (1.0 - x * x) + (x / q) * (x / q));
    };
    const double tilt = hz > 300.0 ? std::sqrt (300.0 / hz) : 1.0;
    return tilt * (res (600.0, 6.0) + 0.6 * res (1400.0, 9.0) + 0.4 * res (2800.0, 12.0)) / 6.0;
}

struct Part
{
    double t0 = 0.0, t1 = 0.0;
    std::function<double (double)> midi; // pitch over time; empty = noise burst
    double amp = 0.5;
    double attack = 0.02, release = 0.02;
};

struct Scene
{
    double fs = 44100.0;
    double dur = 1.0;
    std::vector<Part> parts;
};

inline Part voiced (double t0, double t1, double midi, double vibDepth = 0.0, double vibRate = 5.5, double amp = 0.5)
{
    Part p;
    p.t0 = t0;
    p.t1 = t1;
    p.amp = amp;
    p.midi = [=] (double t) { return midi + vibDepth * std::sin (2.0 * pi * vibRate * (t - t0)); };
    return p;
}
inline Part burst (double t0, double t1, double amp = 0.15)
{
    Part p;
    p.t0 = t0;
    p.t1 = t1;
    p.amp = amp;
    p.attack = 0.003;
    p.release = 0.01;
    return p;
}

inline std::vector<float> renderScene (const Scene& sc)
{
    const auto n = (std::size_t) std::llround (sc.dur * sc.fs);
    std::vector<float> x (n, 0.0f);
    static const std::vector<float> table = []
    {
        std::vector<float> t (8001);
        for (std::size_t i = 0; i < t.size(); ++i) t[i] = float (envelopeAt (std::max (1.0, double (i))));
        return t;
    }();
    std::uint32_t rng = 12345;
    for (const auto& part : sc.parts)
    {
        const auto a = (std::size_t) std::llround (part.t0 * sc.fs), b = std::min (n, (std::size_t) std::llround (part.t1 * sc.fs));
        double phase = 0.0;
        float prevNoise = 0.0f;
        for (std::size_t i = a; i < b; ++i)
        {
            const double t = double (i) / sc.fs;
            double env = 1.0;
            if (t - part.t0 < part.attack) env *= 0.5 - 0.5 * std::cos (pi * (t - part.t0) / part.attack);
            if (part.t1 - t < part.release) env *= 0.5 - 0.5 * std::cos (pi * (part.t1 - t) / part.release);
            if (! part.midi)
            {
                rng = rng * 1664525u + 1013904223u;
                const float w = float (rng >> 8) / 8388608.0f - 1.0f;
                x[i] += float (part.amp * env) * (w - 0.7f * prevNoise);
                prevNoise = w;
                continue;
            }
            const double hz = vm::midiToHz (part.midi (t));
            phase += 2.0 * pi * hz / sc.fs;
            if (phase > 2.0 * pi) phase -= 2.0 * pi;
            const int harmonics = (int) std::min (7000.0 / hz, 0.4 * sc.fs / hz);
            double v = 0.0;
            for (int k = 1; k <= harmonics; ++k)
            {
                const double f = hz * k;
                const auto fi = (std::size_t) f;
                const double e = table[fi] + (f - double (fi)) * (table[fi + 1] - table[fi]);
                v += e * std::sin (k * phase);
            }
            x[i] += float (part.amp * env * v);
        }
    }
    return x;
}

inline vm::PitchTrack trackOf (const Scene& sc, const std::vector<float>& x, double hop = 0.005)
{
    vm::PitchTrack pt;
    pt.hopSeconds = hop;
    const auto frames = (std::size_t) (sc.dur / hop) + 1;
    for (std::size_t f = 0; f < frames; ++f)
    {
        const double t = double (f) * hop;
        float midi = 0.0f, sib = 0.0f;
        for (const auto& part : sc.parts)
            if (t >= part.t0 && t < part.t1)
            {
                if (part.midi) midi = float (part.midi (t));
                else sib = 1.0f;
            }
        double e = 0.0;
        const auto c = (long) std::llround (t * sc.fs), half = (long) std::llround (0.5 * hop * sc.fs);
        long count = 0;
        for (long i = std::max (0L, c - half); i < std::min ((long) x.size(), c + half); ++i, ++count) e += double (x[(std::size_t) i]) * x[(std::size_t) i];
        pt.midi.push_back (midi);
        pt.voiced.push_back (midi > 0.0f ? 1.0f : 0.0f);
        pt.rms.push_back (count > 0 ? float (std::sqrt (e / double (count))) : 0.0f);
        pt.sibilance.push_back (sib);
    }
    return pt;
}

inline vm::Note makeNote (vm::NoteId id, double t0, double t1, float pitch, vm::NoteKind kind = vm::NoteKind::Pitched)
{
    vm::Note n;
    n.id = id;
    n.kind = kind;
    n.srcStart = n.start = t0;
    n.srcEnd = n.end = t1;
    n.detectedPitch = pitch;
    return n;
}

/** A source, its analysis and its notes, ready to render. */
struct Fixture
{
    std::shared_ptr<vm::AudioData> audio = std::make_shared<vm::AudioData>();
    std::shared_ptr<vm::PitchTrack> pitch = std::make_shared<vm::PitchTrack>();
    std::shared_ptr<const vm::PreparedSource> prepared;
    std::vector<vm::Note> notes;
    std::vector<vm::SourceRange> removed;
    std::vector<vm::SourceRange> material;

    void prepare() { prepared = vm::prepareSource (audio, pitch); }
    const std::vector<float>& src (std::size_t ch = 0) const { return audio->channels[ch]; }

    std::vector<std::vector<float>> render (double t0, double t1, double sampleRate = 0.0, double offset = 0.0) const
    {
        vm::RenderRequest r;
        r.source = prepared.get();
        r.notes = &notes;
        r.removedSource = &removed;
        r.material = &material;
        r.trackOffset = offset;
        r.startTime = t0;
        r.endTime = t1;
        r.sampleRate = sampleRate > 0.0 ? sampleRate : audio->sampleRate;
        std::vector<std::vector<float>> out;
        vm::renderTrack (r, out);
        return out;
    }
};

inline Fixture makeFixture (const Scene& sc)
{
    Fixture f;
    f.audio->sampleRate = sc.fs;
    f.audio->channels.push_back (renderScene (sc));
    *f.pitch = trackOf (sc, f.audio->channels[0]);
    f.prepare();
    return f;
}

// ---- measurements --------------------------------------------------------------------------------

inline double rmsOf (const std::vector<float>& x, double fs, double t0, double t1)
{
    const auto a = (std::size_t) std::max (0.0, t0 * fs), b = std::min (x.size(), (std::size_t) (t1 * fs));
    double e = 0.0;
    for (std::size_t i = a; i < b; ++i) e += double (x[i]) * x[i];
    return b > a ? std::sqrt (e / double (b - a)) : 0.0;
}

inline double maxJump (const std::vector<float>& x, std::size_t a = 0, std::size_t b = ~(std::size_t) 0)
{
    double m = 0.0;
    b = std::min (b, x.size());
    for (std::size_t i = a + 1; i < b; ++i) m = std::max (m, (double) std::abs (x[i] - x[i - 1]));
    return m;
}

inline double maxDiff (const std::vector<float>& a, const std::vector<float>& b)
{
    double m = a.size() == b.size() ? 0.0 : 1.0e9;
    for (std::size_t i = 0; i < std::min (a.size(), b.size()); ++i) m = std::max (m, (double) std::abs (a[i] - b[i]));
    return m;
}

/** Best normalised autocorrelation lag in [lo, hi] (fractional), over n samples starting at x. */
inline double bestLag (const float* x, std::size_t n, double lo, double hi, double* value = nullptr)
{
    const int l0 = std::max (1, (int) std::floor (lo)), l1 = (int) std::ceil (hi);
    if ((std::size_t) l1 + 16 >= n) return 0.0;
    const std::size_t w = n - (std::size_t) l1;
    std::vector<double> v ((std::size_t) (l1 - l0 + 1));
    for (int l = l0; l <= l1; ++l)
    {
        double xy = 0.0, xx = 0.0, yy = 0.0;
        for (std::size_t i = 0; i < w; ++i)
        {
            xy += double (x[i]) * x[i + (std::size_t) l];
            xx += double (x[i]) * x[i];
            yy += double (x[i + (std::size_t) l]) * x[i + (std::size_t) l];
        }
        v[(std::size_t) (l - l0)] = xy / std::sqrt (xx * yy + 1.0e-30);
    }
    const auto bi = (std::size_t) (std::max_element (v.begin(), v.end()) - v.begin());
    double lag = double (l0) + double (bi);
    if (bi > 0 && bi + 1 < v.size())
    {
        const double den = v[bi - 1] - 2.0 * v[bi] + v[bi + 1];
        if (den < 0.0) lag += 0.5 * (v[bi - 1] - v[bi + 1]) / den;
    }
    if (value != nullptr) *value = v[bi];
    return lag;
}

/** Pitch in Hz around time t (window seconds wide), searching near guessHz. 0 if it cannot be measured. */
inline double pitchAt (const std::vector<float>& x, double fs, double t, double guessHz, double window = 0.1)
{
    const long a = (long) std::llround ((t - 0.5 * window) * fs), n = (long) std::llround (window * fs);
    if (a < 0 || a + n > (long) x.size()) return 0.0;
    const double period = fs / guessHz;
    const double lag1 = bestLag (x.data() + a, (std::size_t) n, 0.8 * period, 1.25 * period);
    if (lag1 <= 0.0) return 0.0;
    const int mult = 4.0 * lag1 * 1.02 + 20.0 < double (n) * 0.6 ? 4 : 1;
    if (mult == 1) return fs / lag1;
    const double lagM = bestLag (x.data() + a, (std::size_t) n, mult * lag1 - 3.0, mult * lag1 + 3.0);
    return lagM > 0.0 ? fs * mult / lagM : fs / lag1;
}

inline double cents (double hz, double refHz) { return 1200.0 * std::log2 (hz / refHz); }

struct Harmonics
{
    double hz = 0.0;
    std::vector<double> amp; // amplitude of harmonic k at index k - 1
    double hnrDb = 0.0;
};

/** Harmonic amplitudes and harmonic-to-noise ratio of a steady tone in [t0, t1), harmonics up to maxHz.
    The fundamental is refined around guessHz to maximise the harmonic energy. */
inline Harmonics analyseHarmonics (const std::vector<float>& x, double fs, double t0, double t1, double guessHz, double maxHz = 11000.0)
{
    const auto a = (std::size_t) std::llround (t0 * fs), n = (std::size_t) std::llround ((t1 - t0) * fs);
    std::vector<double> w (n), xw (n);
    double sumW = 0.0, sumW2 = 0.0, total = 0.0;
    for (std::size_t i = 0; i < n; ++i)
    {
        w[i] = 0.5 - 0.5 * std::cos (2.0 * pi * (double (i) + 0.5) / double (n));
        xw[i] = w[i] * double (x[a + i]);
        sumW += w[i];
        sumW2 += w[i] * w[i];
        total += xw[i] * xw[i];
    }
    const auto measure = [&] (double hz, std::vector<double>* amps)
    {
        const int count = (int) (maxHz / hz);
        double power = 0.0;
        for (int k = 1; k <= count; ++k)
        {
            const std::complex<double> rot = std::polar (1.0, -2.0 * pi * hz * k / fs);
            std::complex<double> ph (1.0, 0.0), acc (0.0, 0.0);
            for (std::size_t i = 0; i < n; ++i)
            {
                acc += xw[i] * ph;
                ph *= rot;
            }
            const double amp = 2.0 * std::abs (acc) / sumW;
            power += 0.5 * amp * amp * sumW2;
            if (amps != nullptr) amps->push_back (amp);
        }
        return power;
    };
    double best = guessHz, bestPower = -1.0;
    for (double span = 0.01; span > 1.0e-5; span *= 0.25)
    {
        const double centre = best;
        for (int i = -4; i <= 4; ++i)
        {
            const double hz = centre * (1.0 + span * i / 4.0);
            const double power = measure (hz, nullptr);
            if (power > bestPower) { bestPower = power; best = hz; }
        }
    }
    Harmonics h;
    h.hz = best;
    const double power = measure (best, &h.amp);
    h.hnrDb = 10.0 * std::log10 (power / std::max (1.0e-30, total - power));
    return h;
}

/** RMS difference in dB between measured harmonic amplitudes and the test voice's envelope moved by
    formantSemis, after removing the overall level difference. */
inline double envelopeErrorDb (const Harmonics& h, double formantSemis)
{
    const double alpha = std::pow (2.0, formantSemis / 12.0);
    std::vector<double> d;
    for (std::size_t k = 0; k < h.amp.size() && h.hz * double (k + 1) <= 4000.0; ++k) // the test voice ends at 7 kHz
        d.push_back (20.0 * std::log10 (std::max (1.0e-12, h.amp[k])) - 20.0 * std::log10 (envelopeAt (h.hz * double (k + 1) / alpha)));
    double mean = 0.0;
    for (double v : d) mean += v;
    mean /= double (d.size());
    double e = 0.0;
    for (double v : d) e += (v - mean) * (v - mean);
    return std::sqrt (e / double (d.size()));
}

inline void fft (std::vector<std::complex<double>>& a)
{
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i)
    {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap (a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1)
    {
        const std::complex<double> wl = std::polar (1.0, -2.0 * pi / double (len));
        for (std::size_t i = 0; i < n; i += len)
        {
            std::complex<double> w (1.0, 0.0);
            for (std::size_t k = 0; k < len / 2; ++k)
            {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

/** Log-spectral distance in dB between two signals over [t0, t1): RMS over frames (2048-point Hann,
    hop 512) and bins up to maxHz of the difference of the dB magnitudes, each floored 60 dB below the
    frame's peak. Sensitive to both a wrong envelope and noise between the harmonics. */
inline double logSpectralDistance (const std::vector<float>& x, const std::vector<float>& y, double fs, double t0, double t1, double maxHz = 5000.0)
{
    constexpr std::size_t size = 2048, hop = 512;
    const auto bins = (std::size_t) (maxHz / fs * double (size));
    const auto spectrum = [&] (const std::vector<float>& s, std::size_t at)
    {
        std::vector<std::complex<double>> a (size);
        for (std::size_t i = 0; i < size; ++i) a[i] = double (s[at + i]) * (0.5 - 0.5 * std::cos (2.0 * pi * double (i) / double (size)));
        fft (a);
        std::vector<double> db (bins);
        double peak = 1.0e-12;
        for (std::size_t i = 0; i < bins; ++i) peak = std::max (peak, std::abs (a[i]));
        for (std::size_t i = 0; i < bins; ++i) db[i] = 20.0 * std::log10 (std::max (std::abs (a[i]), peak * 1.0e-3));
        return db;
    };
    double sum = 0.0;
    std::size_t count = 0;
    for (auto at = (std::size_t) (t0 * fs); at + size <= std::min ({ x.size(), y.size(), (std::size_t) (t1 * fs) }); at += hop)
    {
        const auto a = spectrum (x, at), b = spectrum (y, at);
        for (std::size_t i = 1; i < bins; ++i) sum += (a[i] - b[i]) * (a[i] - b[i]);
        count += bins - 1;
    }
    return count > 0 ? std::sqrt (sum / double (count)) : 0.0;
}

/** Formant shift in semitones that best explains the measured harmonic amplitudes. */
inline double estimateFormantShift (const Harmonics& h)
{
    double best = 0.0, bestErr = 1.0e9;
    for (double s = -8.0; s <= 8.0; s += 0.1)
    {
        const double e = envelopeErrorDb (h, s);
        if (e < bestErr) { bestErr = e; best = s; }
    }
    return best;
}
} // namespace dsptest

#include "AnalysisTestHelpers.h"
#include "TestKit.h"
#include <algorithm>

using namespace vm;
using vmtest::Synth;

namespace
{
void checkConventions (const AnalysisResult& r, double duration)
{
    for (std::size_t i = 0; i < r.notes.size(); ++i)
    {
        const auto& n = r.notes[i];
        CHECK (n.id == 0);
        CHECK (n.srcStart >= 0.0 && n.srcEnd <= duration + 1.0e-9 && n.srcEnd > n.srcStart);
        CHECK (n.start == n.srcStart && n.end == n.srcEnd);
        CHECK (! n.isEdited());
        if (i > 0) CHECK (n.srcStart >= r.notes[i - 1].srcEnd);
        if (n.kind == NoteKind::Pitched) CHECK (n.detectedPitch > 0.0f);
        else CHECK (n.detectedPitch == 0.0f);
        CHECK (n.detectedPeak >= n.detectedRms && n.detectedRms > 0.0f);
    }
}

/** A legato melody: steady notes joined by short cosine glides centred on the note boundaries. */
struct Melody
{
    std::vector<double> pitches, starts; // starts has one more entry than pitches (the end)
    double glide = 0.04;

    double at (double t) const
    {
        std::size_t k = 0;
        while (k + 1 < pitches.size() && t >= starts[k + 1]) ++k;
        double p = pitches[k];
        if (k + 1 < pitches.size() && t > starts[k + 1] - glide / 2) // first half of the glide into the next note
            p += (pitches[k + 1] - p) * 0.5 * (1.0 - std::cos (vmtest::kPi * (t - (starts[k + 1] - glide / 2)) / glide));
        else if (k > 0 && t < starts[k] + glide / 2)                 // second half of the glide from the previous note
            p = pitches[k - 1] + (p - pitches[k - 1]) * 0.5 * (1.0 - std::cos (vmtest::kPi * (t - (starts[k] - glide / 2)) / glide));
        return p;
    }
};
}

VM_TEST ("a held note with vibrato stays one note")
{
    for (double rate : { 4.0, 5.5, 7.0 })
        for (double depth : { 0.3, 1.0 })
        {
            Synth s (3.0);
            s.tone (0.25, 2.5, [=] (double t) { return 62.0 + depth * std::min (1.0, t / 0.3) * std::sin (2.0 * vmtest::kPi * rate * t); });
            const auto r = analyzeAudio (s.audio());
            checkConventions (r, 3.0);
            CHECK (r.notes.size() == 1);
            if (r.notes.size() != 1) { std::printf ("    (rate %.1f depth %.1f: %zu notes)\n", rate, depth, r.notes.size()); continue; }
            CHECK_NEAR (r.notes[0].detectedPitch, 62.0, 0.1);
            CHECK_NEAR (r.notes[0].srcStart, 0.25, 0.02);
            CHECK_NEAR (r.notes[0].srcEnd, 2.75, 0.02);
        }
}

VM_TEST ("a held note with slow drift stays one note")
{
    Synth s (3.4);
    s.tone (0.2, 3.0, [] (double t) { return 57.0 - 0.45 * t / 3.0 + 0.1 * std::sin (2.0 * vmtest::kPi * 0.7 * t); });
    const auto r = analyzeAudio (s.audio());
    CHECK (r.notes.size() == 1);
    if (r.notes.size() == 1) CHECK_NEAR (r.notes[0].detectedPitch, 56.78, 0.15);
}

VM_TEST ("the scoop into a note does not skew its pitch or become a note")
{
    Synth s (1.4);
    s.tone (0.2, 1.0, [] (double t) { return t < 0.09 ? 64.0 - 2.0 * (0.5 + 0.5 * std::cos (vmtest::kPi * t / 0.09)) : 64.0; });
    const auto r = analyzeAudio (s.audio());
    CHECK (r.notes.size() == 1);
    if (r.notes.size() == 1) CHECK_NEAR (r.notes[0].detectedPitch, 64.0, 0.05);
}

VM_TEST ("a legato melody with short glides is split into its notes")
{
    Melody m;
    m.pitches = { 60, 62, 64, 62, 67, 65, 64, 60, 61, 60 };
    m.starts = { 0.0, 0.4, 0.7, 1.0, 1.5, 1.8, 2.05, 2.3, 2.9, 3.1, 3.6 };
    const double offset = 0.2;
    Synth s (4.0);
    s.tone (offset, m.starts.back(), [&m] (double t) { return m.at (t); });
    const auto r = analyzeAudio (s.audio());
    checkConventions (r, 4.0);

    CHECK (r.notes.size() == m.pitches.size());
    if (r.notes.size() != m.pitches.size())
    {
        for (const auto& n : r.notes) std::printf ("    %.3f-%.3f %.2f\n", n.srcStart, n.srcEnd, n.detectedPitch);
        return;
    }
    for (std::size_t i = 0; i < r.notes.size(); ++i)
    {
        const auto& n = r.notes[i];
        CHECK (n.kind == NoteKind::Pitched);
        CHECK_NEAR (n.detectedPitch, m.pitches[i], 0.08);
        CHECK_NEAR (n.srcStart, offset + m.starts[i], 0.02);     // boundary in the middle of the glide
        CHECK_NEAR (n.srcEnd, offset + m.starts[i + 1], 0.02);
        if (i > 0) CHECK_NEAR (n.srcStart, r.notes[i - 1].srcEnd, 1.0e-9); // legato: no gaps
    }
}

VM_TEST ("slow portamento between two notes puts the boundary mid-transition")
{
    Melody m;
    m.pitches = { 55, 60 };
    m.starts = { 0.0, 0.8, 1.6 };
    m.glide = 0.18;
    Synth s (2.0);
    s.tone (0.2, 1.6, [&m] (double t) { return m.at (t); });
    const auto r = analyzeAudio (s.audio());
    CHECK (r.notes.size() == 2);
    if (r.notes.size() == 2)
    {
        CHECK_NEAR (r.notes[0].srcEnd, 1.0, 0.025);
        CHECK_NEAR (r.notes[0].detectedPitch, 55.0, 0.1);
        CHECK_NEAR (r.notes[1].detectedPitch, 60.0, 0.1);
    }
}

VM_TEST ("notes separated by silence")
{
    Synth s (3.0);
    const double starts[] = { 0.3, 1.2, 2.1 }, pitches[] = { 48.0, 55.0, 52.0 };
    for (int i = 0; i < 3; ++i) s.tone (starts[i], 0.6, pitches[i]);
    const auto r = analyzeAudio (s.audio());
    checkConventions (r, 3.0);
    CHECK (r.notes.size() == 3);
    for (std::size_t i = 0; i < std::min<std::size_t> (3, r.notes.size()); ++i)
    {
        CHECK (r.notes[i].kind == NoteKind::Pitched);
        CHECK_NEAR (r.notes[i].srcStart, starts[i], 0.02);
        CHECK_NEAR (r.notes[i].srcEnd, starts[i] + 0.6, 0.02);
        CHECK_NEAR (r.notes[i].detectedPitch, pitches[i], 0.03);
        CHECK_NEAR (r.notes[i].detectedRms, 0.3 * 0.6 * std::sqrt (0.5 * 1.565), 0.02); // sum of 1/h^2 over 12 partials = 1.565
    }
}

VM_TEST ("re-articulated notes on one pitch are split at the level dips")
{
    Synth s (2.2);
    s.tone (0.2, 1.8, 60.0);
    // three syllables: dip the level by 20 dB for 50 ms at 0.8 s and 1.4 s
    for (std::size_t i = 0; i < s.samples.size(); ++i)
    {
        const double t = double (i) / s.sampleRate;
        for (double dip : { 0.8, 1.4 })
        {
            const double x = std::abs (t - dip) / 0.035;
            if (x < 1.0) s.samples[i] *= float (0.1 + 0.9 * x * x);
        }
    }
    const auto r = analyzeAudio (s.audio());
    CHECK (r.notes.size() == 3);
    if (r.notes.size() == 3)
    {
        CHECK_NEAR (r.notes[0].srcEnd, 0.8, 0.03);
        CHECK_NEAR (r.notes[1].srcEnd, 1.4, 0.03);
        for (const auto& n : r.notes) CHECK_NEAR (n.detectedPitch, 60.0, 0.03);
    }

    // tremolo of a few dB is not a re-articulation
    Synth t (2.2);
    t.tone (0.2, 1.8, 60.0);
    for (std::size_t i = 0; i < t.samples.size(); ++i)
        t.samples[i] *= float (0.8 + 0.2 * std::sin (2.0 * vmtest::kPi * 5.5 * double (i) / t.sampleRate));
    CHECK (analyzeAudio (t.audio()).notes.size() == 1);
}

VM_TEST ("noise bursts between tones become sibilant notes")
{
    Synth s (3.0);
    s.noiseBurst (0.2, 0.12);      // "s" leading into the first note
    s.tone (0.32, 0.5, 57.0);
    s.noiseBurst (0.82, 0.1);      // between two notes
    s.tone (0.92, 0.5, 59.0);
    s.tone (1.7, 0.5, 62.0);       // after a rest
    s.noiseBurst (2.2, 0.15);      // trailing "s"
    s.noiseBurst (2.6, 0.02, 0.05f); // a click: too short to be a note

    const auto r = analyzeAudio (s.audio());
    checkConventions (r, 3.0);
    const auto pitched = vmtest::notesOfKind (r, NoteKind::Pitched), sib = vmtest::notesOfKind (r, NoteKind::Sibilant);
    CHECK (pitched.size() == 3);
    CHECK (sib.size() == 3);
    CHECK (r.notes.size() == 6);
    if (pitched.size() == 3 && sib.size() == 3)
    {
        const double sibStart[] = { 0.2, 0.82, 2.2 }, sibEnd[] = { 0.32, 0.92, 2.35 };
        for (int i = 0; i < 3; ++i)
        {
            CHECK_NEAR (sib[(std::size_t) i].srcStart, sibStart[i], 0.02);
            CHECK_NEAR (sib[(std::size_t) i].srcEnd, sibEnd[i], 0.02);
        }
        CHECK_NEAR (pitched[0].detectedPitch, 57.0, 0.03);
        CHECK_NEAR (pitched[1].detectedPitch, 59.0, 0.03);
        CHECK_NEAR (pitched[2].detectedPitch, 62.0, 0.03);
    }

    // without sibilant detection the noise is absorbed into the neighbouring pitched notes
    AnalysisOptions options;
    options.detectSibilants = false;
    const auto q = analyzeAudio (s.audio(), options);
    checkConventions (q, 3.0);
    CHECK (q.notes.size() == 3);
    CHECK (vmtest::notesOfKind (q, NoteKind::Sibilant).empty());
    if (q.notes.size() == 3)
    {
        CHECK_NEAR (q.notes[0].srcStart, 0.2, 0.02);  // leading noise belongs to the note it leads into
        CHECK_NEAR (q.notes[1].srcStart, 0.82, 0.02);
        CHECK_NEAR (q.notes[2].srcEnd, 2.35, 0.02);   // trailing noise stays with the last note
        CHECK_NEAR (q.notes[0].detectedPitch, 57.0, 0.03);
    }
}

VM_TEST ("no slivers: fragments shorter than 60 ms are merged")
{
    // a 35 ms blip a third above in the middle of a note, and a 30 ms grace note before another
    Synth s (2.4);
    s.tone (0.2, 0.9, [] (double t) { return t > 0.45 && t < 0.485 ? 64.0 : 60.0; });
    s.tone (1.3, 0.8, [] (double t) { return t < 0.03 ? 65.0 : 67.0; });
    const auto r = analyzeAudio (s.audio());
    CHECK (r.notes.size() == 2);
    for (const auto& n : r.notes) CHECK (n.srcDuration() > 0.06);
    if (r.notes.size() == 2)
    {
        CHECK_NEAR (r.notes[0].detectedPitch, 60.0, 0.05);
        CHECK_NEAR (r.notes[1].detectedPitch, 67.0, 0.05);
    }
}

VM_TEST ("measureNote recomputes pitch and level of a changed slice")
{
    Melody m;
    m.pitches = { 60, 64 };
    m.starts = { 0.0, 0.6, 1.2 };
    Synth s (1.6);
    s.tone (0.2, 1.2, [&m] (double t) { return m.at (t); }, 0.3f);
    for (std::size_t i = (std::size_t) (0.8 * s.sampleRate); i < s.samples.size(); ++i) s.samples[i] *= 0.5f; // second note quieter
    const auto audio = s.audio();
    const auto r = analyzeAudio (audio);
    CHECK (r.notes.size() == 2);

    Note n;                 // a note the user drew over the second half only
    n.srcStart = n.start = 0.9;
    n.srcEnd = n.end = 1.3;
    measureNote (audio, *r.pitch, n);
    CHECK_NEAR (n.detectedPitch, 64.0, 0.03);
    CHECK_NEAR (n.detectedRms, 0.5 * 0.3 * 0.6 * std::sqrt (0.5 * 1.565), 0.01);
    CHECK (n.detectedPeak > n.detectedRms && n.detectedPeak < 0.3f);

    n.srcStart = 0.25; n.srcEnd = 0.7; // first note
    measureNote (audio, *r.pitch, n);
    CHECK_NEAR (n.detectedPitch, 60.0, 0.03);

    n.kind = NoteKind::Sibilant;
    measureNote (audio, *r.pitch, n);
    CHECK (n.detectedPitch == 0.0f && n.detectedRms > 0.0f);

    Note outside;           // a slice with no pitch keeps its pitch, level goes to zero
    outside.detectedPitch = 50.0f;
    outside.srcStart = 1.45; outside.srcEnd = 1.55;
    measureNote (audio, *r.pitch, outside);
    CHECK (outside.detectedPitch == 50.0f);
    CHECK (outside.detectedRms < 1.0e-4f);
}

VM_TEST ("percussive: every hit becomes a noise note running to the next onset")
{
    Synth s (3.0);
    const double hits[] = { 0.25, 0.75, 1.0, 1.5, 1.62, 2.4 };
    for (double h : hits) s.hit (h, h == 1.62 ? 0.25f : 0.5f);
    AnalysisOptions options;
    options.algorithm = Algorithm::Percussive;
    const auto r = analyzeAudio (s.audio(), options);
    checkConventions (r, 3.0);
    CHECK (r.notes.size() == 6);
    for (std::size_t i = 0; i < std::min<std::size_t> (6, r.notes.size()); ++i)
    {
        CHECK (r.notes[i].kind == NoteKind::Noise);
        CHECK_NEAR (r.notes[i].srcStart, hits[i], 0.012);
        CHECK (r.notes[i].srcStart <= hits[i] + 0.002); // never cuts into the transient
        CHECK_NEAR (r.notes[i].srcEnd, i + 1 < r.notes.size() ? r.notes[i + 1].srcStart : 3.0, 1.0e-9);
    }
    float loudest = 0.0f;
    for (float v : r.pitch->rms) loudest = std::max (loudest, v);
    CHECK (loudest > 0.05f);
    for (float m : r.pitch->midi) CHECK (m == 0.0f);
}

VM_TEST ("universal: bar sized noise notes cover the whole file")
{
    Synth s (7.3);
    s.tone (0.5, 6.0, 50.0);
    AnalysisOptions options;
    options.algorithm = Algorithm::Universal;
    const auto r = analyzeAudio (s.audio(), options);
    checkConventions (r, 7.3);
    CHECK (r.notes.size() == 4);
    if (r.notes.empty()) return;
    CHECK_NEAR (r.notes.front().srcStart, 0.0, 1.0e-12);
    CHECK_NEAR (r.notes.back().srcEnd, s.audio().duration(), 1.0e-9);
    for (std::size_t i = 0; i < r.notes.size(); ++i)
    {
        CHECK (r.notes[i].kind == NoteKind::Noise);
        if (i > 0) CHECK_NEAR (r.notes[i].srcStart, r.notes[i - 1].srcEnd, 1.0e-12);
    }
    float loudest = 0.0f;
    for (float v : r.pitch->rms) loudest = std::max (loudest, v);
    CHECK (loudest > 0.05f);
}

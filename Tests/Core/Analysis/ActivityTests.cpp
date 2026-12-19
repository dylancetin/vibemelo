// audibleRanges: which stretches of a recording hold sound (transfer coverage, R1-11).
#include "Core/Analysis/Activity.h"
#include "TestKit.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace vm;

namespace
{
AudioData tonesAt (double sr, double seconds, std::vector<std::pair<double, double>> tones, int channels = 1)
{
    AudioData a;
    a.sampleRate = sr;
    a.channels.assign (std::size_t (channels), std::vector<float> (std::size_t (seconds * sr), 0.0f));
    for (const auto& [s, e] : tones)
        for (auto i = std::size_t (s * sr); i < std::size_t (e * sr) && i < a.channels[0].size(); ++i)
            a.channels.back()[i] = 0.3f * float (std::sin (0.05 * double (i))); // only the last channel has sound
    return a;
}
} // namespace

VM_TEST ("audibleRanges trims leading and trailing silence and pads")
{
    const auto a = tonesAt (48000.0, 5.0, { { 1.0, 2.0 } }, 2);
    ActivityOptions o;
    o.pad = 0.05;
    const auto r = audibleRanges (a, 0.0, 5.0, o);
    CHECK (r.size() == 1);
    if (r.size() != 1) return;
    CHECK_NEAR (r[0].start, 0.95, o.window + 1e-9);
    CHECK_NEAR (r[0].end, 2.05, o.window + 1e-9);
}

VM_TEST ("audibleRanges merges short gaps, keeps long ones, and clips to the searched range")
{
    const auto a = tonesAt (44100.0, 6.0, { { 0.0, 1.0 }, { 1.1, 2.0 }, { 3.0, 3.5 } });
    const auto r = audibleRanges (a, 0.2, 3.3);
    CHECK (r.size() == 2);
    if (r.size() != 2) return;
    CHECK_NEAR (r[0].start, 0.2, 1e-9);   // clipped
    CHECK_NEAR (r[0].end, 2.05, 0.006);   // the 0.1 s gap is merged
    CHECK_NEAR (r[1].start, 2.95, 0.006); // the 1 s gap splits
    CHECK_NEAR (r[1].end, 3.3, 1e-9);
}

VM_TEST ("audibleRanges of digital silence and of sound below the threshold is empty")
{
    const auto silent = tonesAt (44100.0, 2.0, {});
    CHECK (audibleRanges (silent, 0.0, 2.0).empty());
    auto quiet = tonesAt (44100.0, 2.0, { { 0.0, 2.0 } });
    for (auto& x : quiet.channels[0]) x *= 1.0e-4f; // about -90 dBFS
    CHECK (audibleRanges (quiet, 0.0, 2.0).empty());
    CHECK (audibleRanges (quiet, 1.0, 0.5).empty());
}

namespace
{
AudioData sineOf (double sr, std::int64_t frames, std::int64_t firstFrame)
{
    AudioData a;
    a.sampleRate = sr;
    a.channels.assign (1, std::vector<float> (std::size_t (frames), 0.0f));
    for (std::int64_t i = 0; i < frames; ++i) a.channels[0][std::size_t (i)] = 0.4f * float (std::sin (0.031 * double (i + firstFrame)));
    return a;
}
} // namespace

VM_TEST ("trimHostFades: a later pass's faded, silent ends over the same earlier audio are left out (R3-03)")
{
    const double sr = 48000.0;
    const auto earlier = sineOf (sr, 96000, 0); // 2 s of material
    const std::int64_t offset = 24000;          // the pass starts at 0.5 s
    auto pass = sineOf (sr, 24000, offset);
    auto& x = pass.channels[0];
    // the host fades in after 300 samples of silence, and fades out over 870 samples before 1150 of silence
    for (std::int64_t i = 0; i < 24000; ++i)
    {
        float g = 1.0f;
        if (i < 300) g = 0.0f;
        else if (i < 900) g = float (i - 300) / 600.0f;
        if (i >= 24000 - 1150) g = 0.0f;
        else if (i >= 24000 - 1150 - 870) g = std::min (g, float (24000 - 1150 - i) / 870.0f);
        x[std::size_t (i)] *= g;
    }
    const auto keep = trimHostFades (pass, earlier, offset, { { 0.0, 2.0 } });
    std::printf ("    kept %lld .. %lld\n", (long long) keep.from, (long long) keep.to);
    CHECK (keep.from >= 900 && keep.from <= 960);
    CHECK (keep.to <= 24000 - 1150 - 870 && keep.to >= 24000 - 1150 - 870 - 60);

    // no earlier material there, other audio, or a long silence (a region cut short): the pass stays whole
    const auto none = trimHostFades (pass, earlier, offset, { { 0.0, 0.4 } });
    CHECK (none.from == 0 && none.to == 24000);
    const auto other = sineOf (sr, 96000, 777);
    const auto otherKeep = trimHostFades (pass, other, offset, { { 0.0, 2.0 } });
    CHECK (otherKeep.from == 0 && otherKeep.to == 24000);
    auto cut = sineOf (sr, 24000, offset);
    std::fill (cut.channels[0].end() - 9600, cut.channels[0].end(), 0.0f); // 200 ms of silence
    const auto cutKeep = trimHostFades (cut, earlier, offset, { { 0.0, 2.0 } });
    CHECK (cutKeep.from == 0 && cutKeep.to == 24000);
    // a pass that is the same audio throughout stays whole
    const auto same = trimHostFades (sineOf (sr, 24000, offset), earlier, offset, { { 0.0, 2.0 } });
    CHECK (same.from == 0 && same.to == 24000);
}

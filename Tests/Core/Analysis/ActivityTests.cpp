// audibleRanges: which stretches of a recording hold sound (transfer coverage, R1-11).
#include "Core/Analysis/Activity.h"
#include "TestKit.h"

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

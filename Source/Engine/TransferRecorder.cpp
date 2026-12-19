#include "TransferRecorder.h"
#include <algorithm>

namespace vm
{
namespace
{
constexpr int spareTarget = 8; // chunks kept ready for the audio thread (about 20 s at 48 kHz)
}

TransferRecorder::TransferRecorder() = default;
TransferRecorder::~TransferRecorder() = default;

TransferRecorder::Chunk* TransferRecorder::takeSpare() noexcept
{
    int s1, n1, s2, n2;
    spareFifo.prepareToRead (1, s1, n1, s2, n2);
    if (n1 + n2 < 1) return nullptr;
    Chunk* c = spare[std::size_t (n1 > 0 ? s1 : s2)];
    spareFifo.finishedRead (1);
    return c;
}

bool TransferRecorder::push (const Event& e) noexcept
{
    int s1, n1, s2, n2;
    eventFifo.prepareToWrite (1, s1, n1, s2, n2);
    if (n1 + n2 < 1) return false;
    events[std::size_t (n1 > 0 ? s1 : s2)] = e;
    eventFifo.finishedWrite (1);
    return true;
}

void TransferRecorder::flush (bool endOfPass, bool byHostBypass) noexcept
{
    Event e;
    e.chunk = current;
    e.startSample = currentStart;
    e.numFrames = fill;
    e.numChannels = passChannels;
    e.sampleRate = passRate;
    e.endOfPass = endOfPass;
    e.endedByHostBypass = endOfPass && byHostBypass;
    e.passId = passCounter.load (std::memory_order_relaxed);
    if (push (e))
        current = nullptr;
    else
        overflow.store (true); // queue full: the chunk is reused and its audio is lost
    fill = 0;
}

void TransferRecorder::record (const float* const* input, int numChannels, int numFrames, std::int64_t timelineSample, double sampleRate) noexcept
{
    numChannels = std::clamp (numChannels, 1, 2);
    int offset = 0;
    if (timelineSample < 0)
    {
        offset = int (std::min<std::int64_t> (numFrames, -timelineSample));
        timelineSample += offset;
    }
    if (offset >= numFrames) return;

    if (active.load (std::memory_order_relaxed) && (timelineSample != expected || sampleRate != passRate || numChannels != passChannels))
        endPass();
    if (! active.load (std::memory_order_relaxed))
    {
        active.store (true, std::memory_order_relaxed);
        passCounter.fetch_add (1, std::memory_order_acq_rel);
        passRate = sampleRate;
        passChannels = numChannels;
    }

    while (offset < numFrames)
    {
        if (current == nullptr)
        {
            current = takeSpare();
            if (current == nullptr)
            {
                overflow.store (true);
                expected = timelineSample + (numFrames - offset);
                return; // the gap shows up as silence in the pass
            }
            currentStart = timelineSample;
            fill = 0;
        }
        else if (fill == 0)
            currentStart = timelineSample;
        const int n = std::min (numFrames - offset, chunkFrames - fill);
        for (int c = 0; c < numChannels; ++c)
            std::copy_n (input[c] + offset, n, current->channels[std::size_t (c)].data() + fill);
        fill += n;
        offset += n;
        timelineSample += n;
        if (fill == chunkFrames) flush (false);
    }
    expected = timelineSample;
}

void TransferRecorder::endPass (bool byHostBypass) noexcept
{
    if (! active.load (std::memory_order_relaxed)) return;
    flush (true, byHostBypass);
    active.store (false, std::memory_order_relaxed);
}

void TransferRecorder::service()
{
    while (spareFifo.getNumReady() < spareTarget)
    {
        Chunk* c = nullptr;
        if (! idle.empty())
        {
            c = idle.back();
            idle.pop_back();
        }
        else
        {
            owned.push_back (std::make_unique<Chunk>());
            c = owned.back().get();
            for (auto& ch : c->channels) ch.assign (std::size_t (chunkFrames), 0.0f);
        }
        int s1, n1, s2, n2;
        spareFifo.prepareToWrite (1, s1, n1, s2, n2);
        if (n1 + n2 < 1)
        {
            idle.push_back (c);
            break;
        }
        spare[std::size_t (n1 > 0 ? s1 : s2)] = c;
        spareFifo.finishedWrite (1);
    }
}

bool TransferRecorder::pop (Event& e)
{
    int s1, n1, s2, n2;
    eventFifo.prepareToRead (1, s1, n1, s2, n2);
    if (n1 + n2 < 1) return false;
    e = events[std::size_t (n1 > 0 ? s1 : s2)];
    eventFifo.finishedRead (1);
    return true;
}

void TransferRecorder::recycle (Chunk* c)
{
    if (c != nullptr) idle.push_back (c);
}
} // namespace vm

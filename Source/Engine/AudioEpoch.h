// Safe reclamation of objects the audio thread may be reading, without locks on the audio thread.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

namespace vm
{
/**
    The audio thread reads shared objects (mix snapshot, render cache blocks) through atomic pointers. Other
    threads replace those pointers and hand the old object to retire(); it is deleted once the audio thread
    can no longer hold it.

    Rules:
      - The audio thread brackets each callback with a ScopedAudioBlock, loads the atomic pointers inside it
        and never keeps a loaded pointer beyond the end of the block.
      - A writer first swaps the atomic pointer, then calls retire() with the old object.

    Why it is safe: the counter is odd while the audio thread is inside a block. If a writer reads an even
    value after its swap, every later block starts after the swap and sees the new pointer, so the old object
    can go at once. If it reads an odd value e, the block in progress may still use the old object; it is
    deleted when the counter has moved on from e. The audio thread only does two atomic increments.
*/
class AudioEpoch
{
public:
    AudioEpoch() = default;
    ~AudioEpoch() { releaseAll(); }

    /** Audio thread only. */
    struct ScopedAudioBlock
    {
        explicit ScopedAudioBlock (AudioEpoch& e) noexcept : epoch (e) { epoch.counter.fetch_add (1, std::memory_order_seq_cst); }
        ~ScopedAudioBlock() noexcept { epoch.counter.fetch_add (1, std::memory_order_seq_cst); }
        AudioEpoch& epoch;
    };

    /** Any non-audio thread. Deletes obj now or as soon as the audio thread has left its current block. */
    template <typename T>
    void retire (T* obj)
    {
        if (obj != nullptr) retireFn ([obj] { delete obj; });
    }

    void retireFn (std::function<void()> deleter)
    {
        const auto e = counter.load (std::memory_order_seq_cst);
        if ((e & 1u) == 0) { deleter(); return; }
        const std::lock_guard<std::mutex> lock (mutex);
        pending.emplace_back (e, std::move (deleter));
    }

    /** Any non-audio thread; call now and then. Deletes what has become unreachable. */
    void collect()
    {
        std::vector<std::pair<std::uint64_t, std::function<void()>>> ready;
        {
            const std::lock_guard<std::mutex> lock (mutex);
            const auto now = counter.load (std::memory_order_seq_cst);
            for (std::size_t i = 0; i < pending.size();)
            {
                if (pending[i].first != now)
                {
                    ready.push_back (std::move (pending[i]));
                    pending[i] = std::move (pending.back());
                    pending.pop_back();
                }
                else
                    ++i;
            }
        }
        for (auto& r : ready) r.second();
    }

    /** Only when the audio thread is known not to run (destruction). */
    void releaseAll()
    {
        std::vector<std::pair<std::uint64_t, std::function<void()>>> all;
        {
            const std::lock_guard<std::mutex> lock (mutex);
            all.swap (pending);
        }
        for (auto& r : all) r.second();
    }

private:
    std::atomic<std::uint64_t> counter { 0 };
    std::mutex mutex; // never taken by the audio thread
    std::vector<std::pair<std::uint64_t, std::function<void()>>> pending;
};
} // namespace vm

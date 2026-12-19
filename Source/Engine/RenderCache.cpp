#include "RenderCache.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace vm
{
// ---- TrackCache --------------------------------------------------------------------------------

TrackCache::TrackCache (double sampleRate, int numChannels)
    : rate (sampleRate), channels (std::clamp (numChannels, 1, 2))
{
    for (auto& t : tables) t.store (nullptr, std::memory_order_relaxed);
}

TrackCache::~TrackCache()
{
    for (auto& t : tables)
        if (auto* table = t.load())
        {
            for (auto& b : table->blocks) delete b.load();
            delete table;
        }
}

const TrackCache::Block* TrackCache::block (std::int64_t index) const noexcept
{
    if (index < 0 || index >= maxBlocks) return nullptr;
    const auto* table = tables[std::size_t (index / tableSize)].load (std::memory_order_acquire);
    return table != nullptr ? table->blocks[std::size_t (index % tableSize)].load (std::memory_order_seq_cst) : nullptr;
}

void TrackCache::setBlock (std::int64_t index, std::unique_ptr<Block> newBlock, AudioEpoch& epoch)
{
    if (index < 0 || index >= maxBlocks) return;
    auto& slot = tables[std::size_t (index / tableSize)];
    auto* table = slot.load (std::memory_order_acquire);
    if (table == nullptr)
    {
        if (newBlock == nullptr) return;
        auto* fresh = new Table();
        for (auto& b : fresh->blocks) b.store (nullptr, std::memory_order_relaxed);
        if (slot.compare_exchange_strong (table, fresh)) table = fresh;
        else delete fresh; // another writer was faster; table now holds theirs
    }
    auto* old = table->blocks[std::size_t (index % tableSize)].exchange (newBlock.release(), std::memory_order_seq_cst);
    epoch.retire (old);
}

void TrackCache::addTo (std::int64_t start, int num, float* destL, float* destR,
                        float gainL, float stepL, float gainR, float stepR) const noexcept
{
    int done = 0;
    while (done < num)
    {
        const std::int64_t pos = start + done;
        if (pos < 0)
        {
            done += int (std::min<std::int64_t> (num - done, -pos));
            continue;
        }
        const std::int64_t index = pos / blockSize;
        const int inBlock = int (pos % blockSize);
        const int n = std::min (num - done, blockSize - inBlock);
        if (const auto* b = block (index))
        {
            const float* srcL = b->samples.data() + inBlock;
            const float* srcR = channels > 1 ? srcL + blockSize : srcL;
            float gl = gainL + stepL * float (done), gr = gainR + stepR * float (done);
            float* dl = destL + done;
            float* dr = destR + done;
            if (stepL == 0.0f && stepR == 0.0f)
            {
                for (int i = 0; i < n; ++i) { dl[i] += srcL[i] * gl; dr[i] += srcR[i] * gr; }
            }
            else
            {
                for (int i = 0; i < n; ++i)
                {
                    dl[i] += srcL[i] * gl;
                    dr[i] += srcR[i] * gr;
                    gl += stepL;
                    gr += stepR;
                }
            }
        }
        done += n;
    }
}

// ---- SourceCache -------------------------------------------------------------------------------

std::shared_ptr<const PreparedSource> SourceCache::get (std::shared_ptr<const AudioData> audio, std::shared_ptr<const PitchTrack> pitch)
{
    if (audio == nullptr || pitch == nullptr) return nullptr;
    {
        const std::lock_guard<std::mutex> lock (mutex);
        for (std::size_t i = 0; i < entries.size(); ++i)
            if (entries[i].audio == audio && entries[i].pitch == pitch)
            {
                auto e = entries[i];
                entries.erase (entries.begin() + std::ptrdiff_t (i));
                entries.push_back (e);
                return e.source;
            }
    }
    auto source = prepareSource (audio, pitch);
    const std::lock_guard<std::mutex> lock (mutex);
    entries.push_back ({ std::move (audio), std::move (pitch), source });
    constexpr std::size_t maxEntries = 6;
    if (entries.size() > maxEntries) entries.erase (entries.begin());
    return source;
}

void SourceCache::clear()
{
    const std::lock_guard<std::mutex> lock (mutex);
    entries.clear();
}

// ---- RenderManager -----------------------------------------------------------------------------

RenderManager::RenderManager (AudioEpoch& e, SourceCache& s, int numThreads) : epoch (e), sources (s)
{
    const int n = std::max (1, numThreads);
    for (int i = 0; i < n; ++i) slots.push_back (std::make_unique<Slot>());
    for (int i = 0; i < n; ++i) threads.emplace_back ([this, i] { run (*slots[std::size_t (i)]); });
}

RenderManager::~RenderManager()
{
    {
        const std::lock_guard<std::mutex> lock (mutex);
        quit = true;
        for (auto& s : slots) s->cancel.store (true);
    }
    wake.notify_all();
    for (auto& t : threads) t.join();
}

void RenderManager::updatePending()
{
    int n = 0;
    for (const auto& [id, t] : tracks)
        n += int (t.dirty.size()) + ((t.needsPrepare || t.preparing) ? 1 : 0);
    for (const auto& s : slots)
        if (s->busy) ++n;
    pending.store (n);
}

void RenderManager::newCache (TrackId id, TrackState& s, int channels)
{
    for (auto& slot : slots)
        if (slot->busy && slot->track == id) slot->cancel.store (true);
    s.cache = std::make_shared<TrackCache> (rate.load(), channels);
    s.dirty.clear();
    s.extentLo = 0;
    s.extentHi = -1;
}

void RenderManager::markBlocks (TrackId id, TrackState& s, std::int64_t first, std::int64_t last)
{
    first = std::max<std::int64_t> (first, 0);
    last = std::min<std::int64_t> (last, TrackCache::maxBlocks - 1);
    if (last < first) return;
    for (auto b = first; b <= last; ++b) s.dirty.insert (b);
    if (s.extentHi < s.extentLo) { s.extentLo = first; s.extentHi = last; }
    else { s.extentLo = std::min (s.extentLo, first); s.extentHi = std::max (s.extentHi, last); }
    for (auto& slot : slots)
        if (slot->busy && slot->track == id && slot->block >= first && slot->block <= last)
            slot->cancel.store (true); // its result would be stale; the block is in the dirty set again
}

void RenderManager::markTime (TrackId id, TrackState& s, double start, double end)
{
    if (! (end > start)) return;
    const double perBlock = double (TrackCache::blockSize) / s.cache->sampleRate();
    const auto first = (std::int64_t) std::floor (start / perBlock);
    const auto last = std::max (first, (std::int64_t) std::ceil (end / perBlock) - 1);
    markBlocks (id, s, first, last);
}

void RenderManager::markWhole (TrackId id, TrackState& s)
{
    const auto lo = s.extentLo, hi = s.extentHi;
    markTime (id, s, std::max (0.0, s.loTime), s.hiTime);
    if (hi >= lo) markBlocks (id, s, lo, hi); // also what was rendered before (it may have to become silence)
}

bool RenderManager::setSampleRate (double newRate)
{
    if (! (newRate > 0.0)) return false;
    {
        const std::lock_guard<std::mutex> lock (mutex);
        if (rate.load() == newRate) return false;
        rate.store (newRate);
        for (auto& [id, s] : tracks)
        {
            newCache (id, s, s.cache->numChannels());
            if (s.audio != nullptr && s.pitch != nullptr) markWhole (id, s);
        }
        updatePending();
    }
    wake.notify_all();
    return true;
}

std::vector<SourceRange> renderMaterial (const std::map<TrackId, TrackExtra>* extras, TrackId id)
{
    std::vector<SourceRange> out;
    if (extras == nullptr) return out;
    const auto it = extras->find (id);
    if (it == extras->end()) return out;
    for (const auto& m : it->second.material)
        if (m.end > m.start) out.push_back ({ m.start, m.end });
    std::sort (out.begin(), out.end(), [] (const SourceRange& a, const SourceRange& b) { return a.start < b.start; });
    std::size_t w = 0; // the renderer wants a crossfade wholly inside one range: abutting ranges are one
    for (const auto& r : out)
    {
        if (w > 0 && r.start <= out[w - 1].end) out[w - 1].end = std::max (out[w - 1].end, r.end);
        else out[w++] = r;
    }
    out.resize (w);
    return out;
}

bool RenderManager::sync (const Document& doc, const std::vector<TrackRange>& dirtyRanges, const std::map<TrackId, TrackExtra>* extras)
{
    bool cachesChanged = false;
    {
        const std::lock_guard<std::mutex> lock (mutex);
        for (auto it = tracks.begin(); it != tracks.end();)
        {
            if (doc.findTrack (it->first) == nullptr)
            {
                for (auto& slot : slots)
                    if (slot->busy && slot->track == it->first) slot->cancel.store (true);
                it = tracks.erase (it);
                cachesChanged = true;
            }
            else
                ++it;
        }

        for (const auto& t : doc.tracks)
        {
            auto& s = tracks[t.id];
            const bool isNew = s.cache == nullptr;
            const int channels = t.audio != nullptr ? int (std::clamp<std::size_t> (t.audio->numChannels(), 1, 2)) : 1;
            const bool sourceChanged = isNew || s.audio != t.audio || s.pitch != t.pitch;
            auto material = renderMaterial (extras, t.id);
            const bool materialChanged = s.material == nullptr || material.size() != s.material->size()
                || ! std::equal (material.begin(), material.end(), s.material->begin(),
                                 [] (const SourceRange& a, const SourceRange& b) { return a.start == b.start && a.end == b.end; });
            const bool whole = sourceChanged || s.offset != t.offset || materialChanged;

            if (isNew || s.cache->numChannels() != channels)
            {
                newCache (t.id, s, channels);
                cachesChanged = true;
            }
            if (sourceChanged)
            {
                s.audio = t.audio;
                s.pitch = t.pitch;
                s.source = nullptr;
                s.needsPrepare = t.audio != nullptr && t.pitch != nullptr;
                if (! s.needsPrepare && ! isNew && s.extentHi >= s.extentLo)
                {
                    newCache (t.id, s, channels); // nothing to render from: the track falls silent
                    cachesChanged = true;
                }
            }
            s.offset = t.offset;
            if (s.notes == nullptr || ! notesEqual (*s.notes, t.notes))
                s.notes = std::make_shared<const std::vector<Note>> (t.notes);
            s.removed = std::make_shared<const std::vector<SourceRange>> (t.removedSource);
            if (materialChanged) s.material = std::make_shared<const std::vector<SourceRange>> (std::move (material));

            if (s.audio == nullptr || s.pitch == nullptr) continue;

            double lo = t.offset, hi = t.endTime();
            for (const auto& n : t.notes) lo = std::min (lo, n.start);
            const double perBlock = double (TrackCache::blockSize) / s.cache->sampleRate();
            // ranges are clamped to where this track has, or ever had, audio
            double clampLo = std::max (0.0, lo), clampHi = hi;
            if (s.extentHi >= s.extentLo)
            {
                clampLo = std::min (clampLo, double (s.extentLo) * perBlock);
                clampHi = std::max (clampHi, double (s.extentHi + 1) * perBlock);
            }
            s.loTime = lo;
            s.hiTime = hi;
            if (whole) markWhole (t.id, s);
            else
                for (const auto& r : dirtyRanges)
                    if (r.track == t.id)
                        markTime (t.id, s, std::max (r.start, clampLo), std::min (r.end, clampHi));
        }
        updatePending();
    }
    wake.notify_all();
    return cachesChanged;
}

std::shared_ptr<TrackCache> RenderManager::cacheFor (TrackId id) const
{
    const std::lock_guard<std::mutex> lock (mutex);
    const auto it = tracks.find (id);
    return it != tracks.end() ? it->second.cache : nullptr;
}

bool RenderManager::waitUntilIdle (int timeoutMs) const
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (timeoutMs);
    while (pending.load() != 0)
    {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }
    return true;
}

void RenderManager::setPaused (bool shouldPause)
{
    {
        const std::lock_guard<std::mutex> lock (mutex);
        paused = shouldPause;
    }
    wake.notify_all();
}

bool RenderManager::isRangeClean (double start, double end) const
{
    const std::lock_guard<std::mutex> lock (mutex);
    for (const auto& [id, s] : tracks)
    {
        if (s.needsPrepare || s.preparing) return false;
        const double perBlock = double (TrackCache::blockSize) / s.cache->sampleRate();
        const auto first = (std::int64_t) std::floor (start / perBlock);
        const auto last = (std::int64_t) std::floor (end / perBlock);
        const auto it = s.dirty.lower_bound (first);
        if (it != s.dirty.end() && *it <= last) return false;
        for (const auto& slot : slots)
            if (slot->busy && slot->track == id && slot->block >= first && slot->block <= last) return false;
    }
    return true;
}

bool RenderManager::read (TrackId id, std::int64_t startSample, int numSamples, std::vector<std::vector<float>>& out) const
{
    const std::lock_guard<std::mutex> lock (mutex); // excludes setBlock, so blocks cannot go away while we copy
    const auto it = tracks.find (id);
    if (it == tracks.end()) return false;
    const auto& cache = *it->second.cache;
    out.assign (std::size_t (cache.numChannels()), std::vector<float> (std::size_t (std::max (0, numSamples)), 0.0f));
    for (int i = 0; i < numSamples;)
    {
        const std::int64_t pos = startSample + i;
        if (pos < 0) { ++i; continue; }
        const int inBlock = int (pos % TrackCache::blockSize);
        const int n = std::min (numSamples - i, TrackCache::blockSize - inBlock);
        if (const auto* b = cache.block (pos / TrackCache::blockSize))
            for (int c = 0; c < cache.numChannels(); ++c)
                std::copy_n (b->samples.data() + c * TrackCache::blockSize + inBlock, n, out[std::size_t (c)].data() + i);
        i += n;
    }
    return true;
}

void RenderManager::run (Slot& slot)
{
    std::unique_lock<std::mutex> lock (mutex);
    for (;;)
    {
        if (quit) return;
        if (paused)
        {
            wake.wait (lock);
            continue;
        }

        // 1. a track whose source must be prepared
        TrackId prepId = 0;
        TrackState* prep = nullptr;
        for (auto& [id, s] : tracks)
            if (s.needsPrepare && ! s.preparing) { prep = &s; prepId = id; break; }
        if (prep != nullptr)
        {
            prep->preparing = true;
            auto audio = prep->audio;
            auto pitch = prep->pitch;
            lock.unlock();
            auto source = sources.get (audio, pitch);
            lock.lock();
            const auto it = tracks.find (prepId);
            if (it != tracks.end())
            {
                it->second.preparing = false;
                if (it->second.audio == audio && it->second.pitch == pitch)
                {
                    it->second.source = std::move (source);
                    it->second.needsPrepare = false;
                }
            }
            updatePending();
            wake.notify_all();
            continue;
        }

        // 2. the dirty block nearest to the priority position: ahead of it first, then behind it
        TrackId bestId = 0;
        TrackState* best = nullptr;
        std::int64_t bestBlock = 0, bestKey = std::numeric_limits<std::int64_t>::max();
        for (auto& [id, s] : tracks)
        {
            if (s.source == nullptr || s.dirty.empty()) continue;
            const double perBlock = double (TrackCache::blockSize) / s.cache->sampleRate();
            const auto want = (std::int64_t) std::floor (std::max (0.0, priority.load()) / perBlock);
            auto it = s.dirty.lower_bound (want);
            const std::int64_t b = it != s.dirty.end() ? *it : *std::prev (s.dirty.end());
            const std::int64_t key = b >= want ? b - want : TrackCache::maxBlocks + (want - b);
            if (key < bestKey) { bestKey = key; best = &s; bestId = id; bestBlock = b; }
        }
        if (best == nullptr)
        {
            wake.wait (lock);
            continue;
        }

        best->dirty.erase (bestBlock);
        slot.track = bestId;
        slot.block = bestBlock;
        slot.busy = true;
        slot.cancel.store (false);
        const auto cache = best->cache;
        const auto source = best->source;
        const auto notes = best->notes;
        const auto removed = best->removed;
        const auto material = best->material;
        const double offset = best->offset;
        lock.unlock();

        const double sr = cache->sampleRate();
        RenderRequest request;
        request.source = source.get();
        request.notes = notes.get();
        request.removedSource = removed.get();
        request.material = material.get();
        request.trackOffset = offset;
        request.startTime = double (bestBlock) * double (TrackCache::blockSize) / sr;
        request.endTime = double (bestBlock + 1) * double (TrackCache::blockSize) / sr;
        request.sampleRate = sr;
        std::vector<std::vector<float>> out;
        const bool ok = renderTrack (request, out, [&slot] { return slot.cancel.load (std::memory_order_relaxed); });

        std::unique_ptr<TrackCache::Block> block;
        if (ok && ! slot.cancel.load() && ! out.empty())
        {
            const int channels = cache->numChannels();
            block = std::make_unique<TrackCache::Block>();
            block->samples.assign (std::size_t (channels * TrackCache::blockSize), 0.0f);
            bool silent = true;
            for (int c = 0; c < channels; ++c)
            {
                const auto& src = out[std::min (std::size_t (c), out.size() - 1)];
                const auto n = std::min (src.size(), std::size_t (TrackCache::blockSize));
                std::copy_n (src.data(), n, block->samples.data() + c * TrackCache::blockSize);
                if (silent)
                    silent = std::all_of (src.begin(), src.begin() + std::ptrdiff_t (n), [] (float v) { return v == 0.0f; });
            }
            if (silent) block.reset(); // a missing block is silence and costs nothing
        }

        lock.lock();
        slot.busy = false;
        if (ok && ! slot.cancel.load())
        {
            const auto it = tracks.find (bestId);
            if (it != tracks.end() && it->second.cache == cache)
            {
                cache->setBlock (bestBlock, std::move (block), epoch);
                counter.fetch_add (1);
            }
        }
        updatePending();
    }
}
} // namespace vm

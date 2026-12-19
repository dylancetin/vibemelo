// Recording of the plugin's input on the audio thread, handed to the message thread without locks.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace vm
{
/**
    The audio thread writes its input into preallocated chunks and passes full chunks (and the last, partial
    one when a pass ends) through a lock-free queue. The message thread keeps a stock of empty chunks ready,
    collects the recorded ones and assembles them into passes.

    A "pass" is one uninterrupted stretch of host playback. A jump of the host position (loop, locate) ends
    the pass and starts a new one.

    Audio thread: record(), endPass(). Message thread: service(), pop(), recycle(). The audio-thread functions
    may also be called from another thread if the caller makes sure that the audio thread is not inside them
    (the Engine hands the recorder over with an atomic flag, see Engine::process).
*/
class TransferRecorder
{
public:
    static constexpr int chunkFrames = 1 << 17;

    struct Chunk
    {
        std::array<std::vector<float>, 2> channels;
    };

    struct Event
    {
        Chunk* chunk = nullptr;         // may be null for a bare "end of pass"
        std::int64_t startSample = 0;   // timeline position of the chunk's first frame, at sampleRate
        int numFrames = 0;
        int numChannels = 0;
        double sampleRate = 0.0;
        bool endOfPass = false;
        bool endedByHostBypass = false; // (with endOfPass) the host bypassed the plugin there (see endPass)
        std::uint64_t passId = 0;       // which pass this belongs to (see lastPassId())
    };

    TransferRecorder();
    ~TransferRecorder();

    /** Audio thread. Appends a block that plays at timelineSample (samples at sampleRate). Frames before
        timeline zero are dropped. Never allocates; if the message thread could not keep up with supplying
        chunks, audio is dropped and overflowed() becomes true. */
    void record (const float* const* input, int numChannels, int numFrames, std::int64_t timelineSample, double sampleRate) noexcept;
    /** Audio thread. Ends the current pass, if any. byHostBypass: the host bypasses the plugin from here on
        (the pass's last samples may be the host's fade-out into that, see trimHostFadeOut). */
    void endPass (bool byHostBypass = false) noexcept;
    /** Any thread. */
    bool isRecording() const noexcept { return active.load (std::memory_order_relaxed); }
    bool overflowed() const noexcept { return overflow.load (std::memory_order_relaxed); }
    /** Any thread. Id of the most recently started pass (passes are numbered 1, 2, ...; 0 = none yet). Events
        carry the id of their pass, so a consumer can drop passes that started before some moment. */
    std::uint64_t lastPassId() const noexcept { return passCounter.load (std::memory_order_acquire); }

    /** Message thread, regularly (about 30 times a second): tops up the stock of empty chunks. */
    void service();
    /** Message thread. Fetches the next recorded piece; false if there is none. */
    bool pop (Event&);
    /** Message thread. Gives a chunk obtained from pop() back. */
    void recycle (Chunk*);

private:
    static constexpr int queueSize = 64;
    Chunk* takeSpare() noexcept;
    bool push (const Event&) noexcept;
    void flush (bool endOfPass, bool byHostBypass = false) noexcept;

    juce::AbstractFifo spareFifo { queueSize }, eventFifo { queueSize };
    std::array<Chunk*, queueSize> spare {};
    std::array<Event, queueSize> events {};
    std::vector<std::unique_ptr<Chunk>> owned; // message thread: every chunk ever allocated
    std::vector<Chunk*> idle;                  // message thread: chunks not in any queue

    // audio thread state
    Chunk* current = nullptr;
    std::int64_t currentStart = 0, expected = 0;
    int fill = 0, passChannels = 0;
    double passRate = 0.0;
    std::atomic<bool> active { false }, overflow { false };
    std::atomic<std::uint64_t> passCounter { 0 };
};
} // namespace vm

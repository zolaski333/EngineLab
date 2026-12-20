#pragma once

#include <enginelab/audio/ImpulseResponseLoader.hpp>

#include <juce_dsp/juce_dsp.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace enginelab {

/** Why a room impulse response was refused. The first five are the decoder's
    (ImpulseResponseLoadError); the last two are checks of the samples. */
enum class ListeningRoomLoadError {
    none,
    missingFile,
    unsupportedOrCorrupt,
    invalidMetadata,
    empty,
    readFailure,
    /** A sample is NaN or infinite. */
    nonFinite,
    /** All samples (nearly) zero: nothing to normalise. */
    silent
};

/** A decoded room impulse response, normalised to unit energy. */
struct ListeningRoomImpulse final {
    juce::AudioBuffer<float> samples;
    double sampleRateHz { 0.0 };
    ListeningRoomLoadError error { ListeningRoomLoadError::none };
    /** Longer than ListeningRoom::maximumImpulseSeconds: the tail was cut. */
    bool truncated { false };

    [[nodiscard]] bool ok() const noexcept {
        return error == ListeningRoomLoadError::none
            && sampleRateHz > 0.0 && samples.getNumSamples() > 0;
    }
};

/** A short English sentence for the error, for the interface. */
[[nodiscard]] juce::String describe(ListeningRoomLoadError error);

/**
 * The listening environment: the user's own room impulse response, convolved
 * with the finished engine sound as the last stage of the chain (after the
 * radiation and the pass-by propagation, before the output safety limiter).
 * VISION.md allows it as a generic element of the render ("the response of a
 * listening environment"); EngineLab ships no impulse response.
 *
 * Off by default. While off (and once a switch-off's fade has ended) process()
 * returns without touching the samples, so the sound is bit-identical to a
 * build without the stage.
 *
 * Threads. decode() and setImpulseResponse() run on any thread but the audio
 * one (they read a file and allocate). The decoded response reaches the audio
 * thread through a one-slot mailbox: the audio thread takes it at the start of
 * process() and hands it to juce::dsp::Convolution, whose loadImpulseResponse()
 * is wait-free and must be called from the thread that processes (JUCE's
 * documentation). JUCE builds the new engine on its own background thread and
 * crossfades from the old one over 50 ms, so a file changed while playing
 * neither allocates on the audio thread nor clicks. Memory handed over is
 * freed by the loading thread, never by the audio one.
 *
 * Level. A response is normalised to unit energy (the sum of its squares over
 * the loudest channel is 1), so white noise keeps its level through the room;
 * JUCE resamples it to the processing rate and scales it by 0.125 / sqrt(energy)
 * (its Normalise::yes), which process() undoes with a gain of 8. A delta is
 * therefore exactly a wire. The wet/dry mix is linear and ramped over 20 ms,
 * as are switching on and off.
 *
 * A mono response is applied to both channels; a stereo one left to left and
 * right to right. The convolution has no latency (non-uniform partitions, a
 * 1,024-sample head), so the dry and wet parts stay aligned.
 *
 * Cost. A callback must finish every block, so what counts is the worst block,
 * not the mean (EngineLabListeningRoomBench, journal 2026-12-20): a longer head
 * lowers the mean but makes one block in every head-length pay the tail's
 * whole transform (a 4,096 head: 29 % of a 256-sample block at p99 for a 5.4 s
 * room, against 20 % with 1,024). A response is cut at 3 s (11 % at p99, 2.7 %
 * mean), with a 20 ms fade: real time is a hard limit, and a listening room
 * or a car cabin rings well under it.
 */
class ListeningRoom final {
public:
    /** A longer tail is cut, with a 20 ms fade, and reported. */
    static constexpr double maximumImpulseSeconds = 3.0;
    /** What the decoder reads at most: 3 s at 192 kHz. */
    static constexpr juce::int64 maximumImpulseSamples = 576'000;
    static constexpr float defaultWetMix = 1.0F;

    /** The non-uniform convolution's head, in samples (JUCE rounds it up to a
        power of two, at least 64); the tail runs in partitions of this size. */
    static constexpr int defaultHeadSamples = 1'024;

    explicit ListeningRoom(int headSamples = defaultHeadSamples);
    ~ListeningRoom();
    ListeningRoom(const ListeningRoom&) = delete;
    ListeningRoom& operator=(const ListeningRoom&) = delete;

    /** Reads and checks a WAV/AIFF/FLAC file, normalised; not the audio thread. */
    [[nodiscard]] static ListeningRoomImpulse decode(const juce::File& file);
    /** Checks and normalises samples already in memory (decode() ends here). */
    [[nodiscard]] static ListeningRoomImpulse fromSamples(
        juce::AudioBuffer<float> samples, double sampleRateHz);

    /** Not the audio thread. Allocates; stereo, up to `maximumBlockSize`. */
    void prepare(double sampleRateHz, int maximumBlockSize);
    /** Hands a decoded response to the audio thread; not the audio thread.
        Refuses (returns false, nothing changes) a response that is not ok(). */
    bool setImpulseResponse(const ListeningRoomImpulse& impulse);

    /** Any thread. */
    void setEnabled(bool enabled) noexcept { enabled_.store(enabled, std::memory_order_relaxed); }
    [[nodiscard]] bool enabled() const noexcept { return enabled_.load(std::memory_order_relaxed); }
    /** 0 = dry only, 1 = the room only. */
    void setWetMix(float wetMix) noexcept;
    [[nodiscard]] float wetMix() const noexcept { return wetMix_.load(std::memory_order_relaxed); }
    /** A response has reached the audio thread. */
    [[nodiscard]] bool hasImpulseResponse() const noexcept {
        return impulseInstalled_.load(std::memory_order_acquire);
    }
    /** The stage is running (switched on, or fading out). */
    [[nodiscard]] bool processing() const noexcept { return processing_.load(std::memory_order_relaxed); }

    /** The audio thread. Replaces `count` samples of each channel. */
    void process(float* left, float* right, int count) noexcept;
    /** The audio thread, or with the audio stopped. */
    void reset() noexcept;

    /** The convolver's current response length, at the processing rate (tests). */
    [[nodiscard]] int currentImpulseLength() const { return convolution_.getCurrentIRSize(); }

private:
    struct Pending final {
        juce::AudioBuffer<float> samples;
        double sampleRateHz { 0.0 };
        std::atomic<bool> consumed { false };
    };

    void installPending() noexcept;
    void collectConsumed();

    juce::dsp::Convolution convolution_;
    std::atomic<Pending*> incoming_ { nullptr };
    /** Owned by the loading side; freed there once the audio thread is done. */
    std::vector<std::unique_ptr<Pending>> inFlight_;
    std::mutex loaderMutex_;

    std::atomic<bool> enabled_ { false };
    std::atomic<float> wetMix_ { defaultWetMix };
    std::atomic<bool> impulseInstalled_ { false };
    std::atomic<bool> processing_ { false };

    juce::AudioBuffer<float> dry_;
    double sampleRateHz_ { 48'000.0 };
    int maximumBlockSize_ { 0 };
    float mix_ { 0.0F };
    float mixStep_ { 1.0F / 960.0F };
    bool running_ { false };
};

} // namespace enginelab

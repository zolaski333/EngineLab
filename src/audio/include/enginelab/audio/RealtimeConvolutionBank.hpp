#pragma once

#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <vector>
#include <span>

namespace enginelab {

/** Fixed-path, partitioned FIR bank prepared off the realtime callback. */
class RealtimeConvolutionBank final {
public:
    /** Paths a bank holds until setPathCount() says otherwise: the 8 every
     *  engine had before the paths followed the engine. */
    static constexpr std::size_t defaultPaths = 8;

    RealtimeConvolutionBank() { setPathCount(defaultPaths); }
    /** One convolver per exhaust path of the engine (never fewer than
     *  defaultPaths). Allocates and forgets every loaded response: before
     *  load() and prepare(), off the audio thread. */
    void setPathCount(std::size_t paths);
    [[nodiscard]] std::size_t pathCount() const noexcept { return pathCount_; }

    void load(std::size_t pathIndex, std::span<const float> monoSamples,
              double sourceSampleRate);
    void load(std::size_t pathIndex, juce::AudioBuffer<float>&& samples,
              double sourceSampleRate);
    void prepare(double sampleRate, int maximumBlockSize, int channels);
    void reset() noexcept;
    void beginBlock(int channels, int sampleCount) noexcept;
    void addInput(std::size_t pathIndex, int channel, int sample, float value) noexcept;
    void process(int sampleCount) noexcept;
    [[nodiscard]] float wetSample(int channel, int sample) const noexcept;
    [[nodiscard]] bool hasImpulseResponse(std::size_t pathIndex) const noexcept;
    [[nodiscard]] bool hasAnyImpulseResponse() const noexcept;

private:
    std::size_t pathCount_ { 0 };
    std::vector<std::unique_ptr<juce::dsp::Convolution>> convolvers_;
    std::vector<juce::AudioBuffer<float>> buffers_;
    // JUCE's Convolution accepts asynchronous IR replacement. Keep the small
    // project-side publication flag atomic as it crosses UI/audio threads too.
    std::unique_ptr<std::atomic<bool>[]> loaded_;
    int preparedChannels_ { 2 };
    int maximumBlockSize_ { 0 };
};

} // namespace enginelab

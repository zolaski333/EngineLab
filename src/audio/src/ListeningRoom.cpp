#include <enginelab/audio/ListeningRoom.hpp>

#include <algorithm>
#include <cmath>

namespace enginelab {

namespace {

/** JUCE's Normalise::yes scales a response to 0.125 / sqrt(energy); undone here. */
constexpr float juceNormalisationInverse = 8.0F;
/** A switch, a mix change or a fade: 20 ms from one end to the other. */
constexpr double mixRampSeconds = 0.020;
/** Below this energy a response is treated as silence (a peak under ~-100 dBFS). */
constexpr double silentEnergy = 1.0e-10;
/** The fade where a response longer than the limit is cut. */
constexpr double cutFadeSeconds = 0.020;

[[nodiscard]] ListeningRoomLoadError fromLoader(ImpulseResponseLoadError error) noexcept {
    switch (error) {
    case ImpulseResponseLoadError::none: return ListeningRoomLoadError::none;
    case ImpulseResponseLoadError::missingFile: return ListeningRoomLoadError::missingFile;
    case ImpulseResponseLoadError::unsupportedOrCorrupt: return ListeningRoomLoadError::unsupportedOrCorrupt;
    case ImpulseResponseLoadError::invalidMetadata: return ListeningRoomLoadError::invalidMetadata;
    case ImpulseResponseLoadError::empty: return ListeningRoomLoadError::empty;
    case ImpulseResponseLoadError::readFailure: return ListeningRoomLoadError::readFailure;
    }
    return ListeningRoomLoadError::readFailure;
}

} // namespace

juce::String describe(ListeningRoomLoadError error) {
    switch (error) {
    case ListeningRoomLoadError::none: return "loaded";
    case ListeningRoomLoadError::missingFile: return "file not found";
    case ListeningRoomLoadError::unsupportedOrCorrupt: return "not a readable audio file";
    case ListeningRoomLoadError::invalidMetadata: return "invalid audio metadata";
    case ListeningRoomLoadError::empty: return "the file holds no samples";
    case ListeningRoomLoadError::readFailure: return "the samples could not be read";
    case ListeningRoomLoadError::nonFinite: return "the file holds invalid (non-finite) samples";
    case ListeningRoomLoadError::silent: return "the impulse response is silent";
    }
    return "unknown error";
}

ListeningRoom::ListeningRoom(int headSamples)
    : convolution_(juce::dsp::Convolution::NonUniform { std::max(64, headSamples) }) {}
ListeningRoom::~ListeningRoom() = default;

ListeningRoomImpulse ListeningRoom::decode(const juce::File& file) {
    auto loaded = loadImpulseResponseFile(file, maximumImpulseSamples);
    if (!loaded.ok()) {
        ListeningRoomImpulse refused;
        refused.error = loaded.error != ImpulseResponseLoadError::none
            ? fromLoader(loaded.error) : ListeningRoomLoadError::empty;
        return refused;
    }
    auto samples = std::move(loaded.samples);
    auto truncated = loaded.truncated;
    const auto keep = static_cast<int>(std::ceil(maximumImpulseSeconds * loaded.sampleRateHz));
    if (samples.getNumSamples() > keep) {
        samples.setSize(samples.getNumChannels(), keep, true);
        const auto fade = std::min(keep, static_cast<int>(std::ceil(cutFadeSeconds * loaded.sampleRateHz)));
        samples.applyGainRamp(keep - fade, fade, 1.0F, 0.0F);
        truncated = true;
    }
    auto result = fromSamples(std::move(samples), loaded.sampleRateHz);
    result.truncated = truncated;
    return result;
}

ListeningRoomImpulse ListeningRoom::fromSamples(juce::AudioBuffer<float> samples, double sampleRateHz) {
    ListeningRoomImpulse result;
    if (!(sampleRateHz > 0.0) || !std::isfinite(sampleRateHz)) {
        result.error = ListeningRoomLoadError::invalidMetadata;
        return result;
    }
    const auto channels = std::min(samples.getNumChannels(), 2);
    const auto length = samples.getNumSamples();
    if (channels <= 0 || length <= 0) {
        result.error = ListeningRoomLoadError::empty;
        return result;
    }
    double loudestEnergy = 0.0;
    for (int channel = 0; channel < channels; ++channel) {
        const auto* data = samples.getReadPointer(channel);
        double energy = 0.0;
        for (int index = 0; index < length; ++index) {
            if (!std::isfinite(data[index])) {
                result.error = ListeningRoomLoadError::nonFinite;
                return result;
            }
            energy += static_cast<double>(data[index]) * data[index];
        }
        loudestEnergy = std::max(loudestEnergy, energy);
    }
    if (!(loudestEnergy > silentEnergy)) {
        result.error = ListeningRoomLoadError::silent;
        return result;
    }
    result.samples.setSize(channels, length);
    const auto scale = static_cast<float>(1.0 / std::sqrt(loudestEnergy));
    for (int channel = 0; channel < channels; ++channel)
        result.samples.copyFrom(channel, 0, samples.getReadPointer(channel), length, scale);
    result.sampleRateHz = sampleRateHz;
    return result;
}

void ListeningRoom::setWetMix(float wetMix) noexcept {
    wetMix_.store(std::isfinite(wetMix) ? std::clamp(wetMix, 0.0F, 1.0F) : defaultWetMix,
                  std::memory_order_relaxed);
}

void ListeningRoom::prepare(double sampleRateHz, int maximumBlockSize) {
    const std::lock_guard lock(loaderMutex_);
    // Unprepared until the end: a throw below leaves process() a no-op.
    maximumBlockSize_ = 0;
    sampleRateHz_ = sampleRateHz > 0.0 ? sampleRateHz : 48'000.0;
    const auto blockSize = std::max(1, maximumBlockSize);
    mixStep_ = static_cast<float>(1.0 / (mixRampSeconds * sampleRateHz_));
    dry_.setSize(2, blockSize, false, true, false);
    dry_.clear();
    // The audio is stopped: a waiting response is installed here, so that
    // JUCE's prepare() builds its engine before the first block.
    installPending();
    // Until a response is loaded JUCE runs a bare unit impulse, unnormalised:
    // through the gain of 8 it would be +18 dB while the first file's engine
    // is being built. A unit impulse normalised like every response is a wire.
    if (!impulseInstalled_.load(std::memory_order_acquire)) {
        juce::AudioBuffer<float> wire(1, 1);
        wire.setSample(0, 0, 1.0F);
        convolution_.loadImpulseResponse(std::move(wire), sampleRateHz_, juce::dsp::Convolution::Stereo::no,
            juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::yes);
    }
    convolution_.prepare({ sampleRateHz_, static_cast<juce::uint32>(blockSize), 2 });
    collectConsumed();
    running_ = false;
    mix_ = 0.0F;
    processing_.store(false, std::memory_order_relaxed);
    maximumBlockSize_ = blockSize;
}

bool ListeningRoom::setImpulseResponse(const ListeningRoomImpulse& impulse) {
    if (!impulse.ok()) return false;
    auto pending = std::make_unique<Pending>();
    pending->samples.makeCopyOf(impulse.samples);
    pending->sampleRateHz = impulse.sampleRateHz;
    const std::lock_guard lock(loaderMutex_);
    auto* raw = pending.get();
    inFlight_.push_back(std::move(pending));
    // A response the audio thread has not taken yet is replaced: only this
    // side can still see it, so it is freed here.
    if (auto* replaced = incoming_.exchange(raw, std::memory_order_acq_rel); replaced != nullptr)
        std::erase_if(inFlight_, [replaced](const auto& item) { return item.get() == replaced; });
    collectConsumed();
    return true;
}

void ListeningRoom::collectConsumed() {
    std::erase_if(inFlight_, [](const auto& item) {
        return item->consumed.load(std::memory_order_acquire);
    });
}

void ListeningRoom::installPending() noexcept {
    auto* pending = incoming_.exchange(nullptr, std::memory_order_acq_rel);
    if (pending == nullptr) return;
    const auto stereo = pending->samples.getNumChannels() > 1
        ? juce::dsp::Convolution::Stereo::yes : juce::dsp::Convolution::Stereo::no;
    // Wait-free: the buffer moves into JUCE's command; its engine is built on
    // JUCE's background thread and crossfaded in.
    convolution_.loadImpulseResponse(std::move(pending->samples), pending->sampleRateHz, stereo,
        juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::yes);
    pending->consumed.store(true, std::memory_order_release);
    impulseInstalled_.store(true, std::memory_order_release);
}

void ListeningRoom::reset() noexcept {
    convolution_.reset();
    running_ = false;
    mix_ = 0.0F;
    processing_.store(false, std::memory_order_relaxed);
}

void ListeningRoom::process(float* left, float* right, int count) noexcept {
    if (left == nullptr || count <= 0 || maximumBlockSize_ <= 0) return;
    installPending();
    const auto on = enabled_.load(std::memory_order_relaxed)
        && impulseInstalled_.load(std::memory_order_relaxed);
    if (!running_) {
        // Off, and the fade-out over: the samples are not touched.
        if (!on) return;
        // A fresh start: no tail of what was heard before the switch-off.
        convolution_.reset();
        running_ = true;
        mix_ = 0.0F;
        processing_.store(true, std::memory_order_relaxed);
    }
    const auto target = on ? wetMix_.load(std::memory_order_relaxed) : 0.0F;
    const auto channels = right != nullptr ? 2 : 1;
    for (int offset = 0; offset < count; offset += maximumBlockSize_) {
        const auto length = std::min(maximumBlockSize_, count - offset);
        float* pointers[2] { left + offset, right != nullptr ? right + offset : nullptr };
        for (int channel = 0; channel < channels; ++channel)
            dry_.copyFrom(channel, 0, pointers[channel], length);
        juce::dsp::AudioBlock<float> block(pointers, static_cast<std::size_t>(channels),
                                           static_cast<std::size_t>(length));
        convolution_.process(juce::dsp::ProcessContextReplacing<float>(block));
        for (int index = 0; index < length; ++index) {
            if (mix_ < target) mix_ = std::min(target, mix_ + mixStep_);
            else if (mix_ > target) mix_ = std::max(target, mix_ - mixStep_);
            const auto wetGain = mix_ * juceNormalisationInverse;
            const auto dryGain = 1.0F - mix_;
            for (int channel = 0; channel < channels; ++channel) {
                auto& sample = pointers[channel][index];
                sample = dry_.getSample(channel, index) * dryGain + sample * wetGain;
            }
        }
    }
    if (!on && mix_ <= 0.0F) {
        running_ = false;
        processing_.store(false, std::memory_order_relaxed);
    }
}

} // namespace enginelab

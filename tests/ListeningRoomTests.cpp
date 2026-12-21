// The listening room (ListeningRoom): the user's room impulse response as the
// last stage of the chain. Off, or on without a response, it leaves every
// sample bit-identical; a delta is a wire and a delayed delta a pure delay, at
// any wet/dry mix; a file that is missing, not audio, empty, silent or holds a
// NaN is refused with its reason and the loaded room stays; a response
// changed while the sound plays, from another thread, and switching the room
// on and off, neither click nor allocate on the audio thread.

#include <enginelab/audio/ListeningRoom.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <new>
#include <numbers>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// Every allocation is counted while the flag is up on the counting thread.
namespace {
thread_local bool countingAllocations = false;
std::atomic<long> audioThreadAllocations { 0 };
void noteAllocation() noexcept {
    if (countingAllocations) audioThreadAllocations.fetch_add(1, std::memory_order_relaxed);
}
} // namespace

// GCC pairs these replaced operators with the library's own and reads every
// free() below as a mismatch (-Wmismatched-new-delete): both sides are ours.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif
void* operator new(std::size_t size) {
    noteAllocation();
    if (auto* memory = std::malloc(size == 0 ? 1 : size)) return memory;
    throw std::bad_alloc {};
}
void* operator new[](std::size_t size) {
    noteAllocation();
    if (auto* memory = std::malloc(size == 0 ? 1 : size)) return memory;
    throw std::bad_alloc {};
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace {

using enginelab::ListeningRoom;
using enginelab::ListeningRoomImpulse;
using enginelab::ListeningRoomLoadError;

void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

constexpr double rate = 48'000.0;
constexpr int block = 256;

/** A reproducible noise, the same every run. */
struct Noise final {
    std::uint32_t state { 0x12345678U };
    float next() noexcept {
        state = state * 1'664'525U + 1'013'904'223U;
        return static_cast<float>(state >> 8U) / static_cast<float>(1U << 24U) - 0.5F;
    }
};

[[nodiscard]] ListeningRoomImpulse impulse(std::vector<std::vector<float>> channels) {
    std::size_t length = 0;
    for (const auto& channel : channels) length = std::max(length, channel.size());
    juce::AudioBuffer<float> samples(static_cast<int>(channels.size()), static_cast<int>(length));
    samples.clear();
    for (std::size_t channel = 0; channel < channels.size(); ++channel)
        for (std::size_t index = 0; index < channels[channel].size(); ++index)
            samples.setSample(static_cast<int>(channel), static_cast<int>(index), channels[channel][index]);
    auto result = ListeningRoom::fromSamples(std::move(samples), rate);
    require(result.ok(), "a valid response is accepted");
    return result;
}

[[nodiscard]] std::vector<float> delta(std::size_t delay, float amplitude = 1.0F) {
    std::vector<float> samples(delay + 1, 0.0F);
    samples[delay] = amplitude;
    return samples;
}

/** Runs silent blocks until the convolver holds a response this long, then
    lets JUCE's 50 ms crossfade and the 20 ms mix ramp end. */
void settle(ListeningRoom& room, int expectedLength) {
    std::vector<float> left(block), right(block);
    for (int attempt = 0; attempt < 4'000 && room.currentImpulseLength() != expectedLength; ++attempt) {
        std::fill(left.begin(), left.end(), 0.0F);
        std::fill(right.begin(), right.end(), 0.0F);
        room.process(left.data(), right.data(), block);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(room.currentImpulseLength() == expectedLength, "the response reaches the convolver");
    for (int index = 0; index < static_cast<int>(0.2 * rate) / block; ++index) {
        std::fill(left.begin(), left.end(), 0.0F);
        std::fill(right.begin(), right.end(), 0.0F);
        room.process(left.data(), right.data(), block);
    }
}

struct Heard final {
    std::vector<float> inLeft, inRight, outLeft, outRight;
};

[[nodiscard]] Heard listen(ListeningRoom& room, int blocks, Noise& noise) {
    Heard heard;
    std::vector<float> left(block), right(block);
    for (int index = 0; index < blocks; ++index) {
        for (int sample = 0; sample < block; ++sample) {
            left[static_cast<std::size_t>(sample)] = noise.next();
            right[static_cast<std::size_t>(sample)] = noise.next();
        }
        heard.inLeft.insert(heard.inLeft.end(), left.begin(), left.end());
        heard.inRight.insert(heard.inRight.end(), right.begin(), right.end());
        room.process(left.data(), right.data(), block);
        heard.outLeft.insert(heard.outLeft.end(), left.begin(), left.end());
        heard.outRight.insert(heard.outRight.end(), right.begin(), right.end());
    }
    return heard;
}

/** max |out[n] - (dry x[n] + wet x[n - delay])| over the run. */
[[nodiscard]] float worstError(const std::vector<float>& in, const std::vector<float>& out,
                               std::size_t delay, float wet) {
    float worst = 0.0F;
    for (std::size_t index = delay; index < in.size(); ++index) {
        const auto expected = (1.0F - wet) * in[index] + wet * in[index - delay];
        worst = std::max(worst, std::abs(out[index] - expected));
    }
    return worst;
}

void checkOffIsBitIdentical() {
    ListeningRoom room;
    room.prepare(rate, block);
    Noise noise;
    // Off with no response, on with no response, off with one: untouched.
    for (const auto stage : { 0, 1, 2 }) {
        if (stage == 1) room.setEnabled(true);
        if (stage == 2) {
            room.setEnabled(false);
            require(room.setImpulseResponse(impulse({ delta(7) })), "a response loads");
        }
        const auto heard = listen(room, 40, noise);
        require(heard.inLeft == heard.outLeft && heard.inRight == heard.outRight,
                "the room off, or without a response, leaves every sample as it was");
        require(!room.processing(), "the room off does not run");
    }
}

void checkDeltaIsAWire() {
    ListeningRoom room;
    // Loaded before prepare(), as at start-up: installed by prepare() itself.
    require(room.setImpulseResponse(impulse({ { 0.25F } })), "a delta loads");
    room.prepare(rate, block);
    room.setEnabled(true);
    room.setWetMix(1.0F);
    settle(room, 1);
    Noise noise;
    const auto heard = listen(room, 100, noise);
    require(worstError(heard.inLeft, heard.outLeft, 0, 1.0F) < 1.0e-5F
                && worstError(heard.inRight, heard.outRight, 0, 1.0F) < 1.0e-5F,
            "a delta (of any amplitude: normalised) is a wire, both channels");
}

void checkDelayedDelta() {
    ListeningRoom room;
    room.prepare(rate, block);
    room.setEnabled(true);
    // Loaded while running, as a user does.
    require(room.setImpulseResponse(impulse({ delta(100, 3.0F) })), "a delayed delta loads");
    settle(room, 101);
    Noise noise;
    for (const auto wet : { 1.0F, 0.5F, 0.0F }) {
        room.setWetMix(wet);
        (void)listen(room, 10, noise); // the 20 ms ramp to the new mix
        const auto heard = listen(room, 100, noise);
        require(worstError(heard.inLeft, heard.outLeft, 100, wet) < 1.0e-5F
                    && worstError(heard.inRight, heard.outRight, 100, wet) < 1.0e-5F,
                "a delayed delta is a 100-sample delay, mixed with the dry sound at " + std::to_string(wet));
    }

    // A stereo response: each channel its own.
    room.setWetMix(1.0F);
    // (A length of its own, so settle() waits for it.)
    require(room.setImpulseResponse(impulse({ delta(120), delta(40) })), "a stereo response loads");
    settle(room, 121);
    const auto heard = listen(room, 100, noise);
    const auto leftError = worstError(heard.inLeft, heard.outLeft, 120, 1.0F);
    const auto rightError = worstError(heard.inRight, heard.outRight, 40, 1.0F);
    require(leftError < 1.0e-5F && rightError < 1.0e-5F,
            "a stereo response is applied left to left and right to right: worst "
                + std::to_string(leftError) + " and " + std::to_string(rightError));
}

[[nodiscard]] juce::File writeWav(const juce::File& file, int channels, int bits,
                                  const std::vector<float>& samples) {
    (void)file.deleteFile();
    juce::WavAudioFormat wav;
    auto stream = std::make_unique<juce::FileOutputStream>(file);
    require(stream->openedOk(), "the test can write a WAV");
    std::unique_ptr<juce::OutputStream> output = std::move(stream);
    auto writer = wav.createWriterFor(output, juce::AudioFormatWriterOptions {}
        .withSampleRate(rate)
        .withNumChannels(channels)
        .withBitsPerSample(bits)
        .withSampleFormat(bits == 32 ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
                                     : juce::AudioFormatWriterOptions::SampleFormat::integral));
    require(writer != nullptr, "the test has a WAV writer");
    if (!samples.empty()) {
        juce::AudioBuffer<float> buffer(channels, static_cast<int>(samples.size()));
        for (int channel = 0; channel < channels; ++channel)
            for (std::size_t index = 0; index < samples.size(); ++index)
                buffer.setSample(channel, static_cast<int>(index), samples[index]);
        require(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()), "the test WAV is written");
    }
    writer.reset();
    return file;
}

void checkInvalidFilesAreRefused() {
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("EngineLabListeningRoomTests");
    (void)folder.createDirectory();

    const auto good = ListeningRoom::decode(writeWav(folder.getChildFile("delay.wav"), 1, 24, delta(100, 0.5F)));
    require(good.ok() && good.samples.getNumSamples() == 101 && !good.truncated, "a delayed-delta WAV decodes");
    require(std::abs(good.samples.getSample(0, 100) - 1.0F) < 1.0e-6F, "a decoded response has unit energy");

    // A response longer than the limit is cut there, faded, and says so.
    std::vector<float> tail(static_cast<std::size_t>(4.0 * rate), 0.0F);
    for (std::size_t index = 0; index < tail.size(); ++index)
        tail[index] = 0.5F * std::exp(-static_cast<float>(index) / 96'000.0F) * (index % 2 == 0 ? 1.0F : -1.0F);
    const auto cut = ListeningRoom::decode(writeWav(folder.getChildFile("long.wav"), 1, 24, tail));
    const auto kept = static_cast<int>(ListeningRoom::maximumImpulseSeconds * rate);
    require(cut.ok() && cut.truncated && cut.samples.getNumSamples() == kept,
            "a 4 s response is cut at 3 s: " + std::to_string(cut.samples.getNumSamples()));
    const auto beforeFade = std::abs(cut.samples.getSample(0, kept - 2'000));
    require(beforeFade > 1.0e-4F && std::abs(cut.samples.getSample(0, kept - 1)) < 0.01F * beforeFade,
            "the cut is faded over its last 20 ms only");

    ListeningRoom room;
    room.prepare(rate, block);
    room.setEnabled(true);
    require(room.setImpulseResponse(good), "the good file loads");
    settle(room, 101);

    const auto garbage = folder.getChildFile("garbage.wav");
    (void)garbage.replaceWithText("this is not a RIFF file at all, only words");
    auto nan = delta(10);
    nan[3] = std::numeric_limits<float>::quiet_NaN();
    const std::vector<std::pair<juce::File, ListeningRoomLoadError>> refused {
        { folder.getChildFile("missing.wav"), ListeningRoomLoadError::missingFile },
        { garbage, ListeningRoomLoadError::unsupportedOrCorrupt },
        { writeWav(folder.getChildFile("empty.wav"), 1, 16, {}), ListeningRoomLoadError::empty },
        { writeWav(folder.getChildFile("silent.wav"), 2, 16, std::vector<float>(4'800, 0.0F)),
          ListeningRoomLoadError::silent },
        { writeWav(folder.getChildFile("nan.wav"), 1, 32, nan), ListeningRoomLoadError::nonFinite },
    };
    (void)folder.getChildFile("missing.wav").deleteFile();
    for (const auto& [file, expected] : refused) {
        const auto decoded = ListeningRoom::decode(file);
        require(!decoded.ok() && decoded.error == expected,
                "a bad file is refused with its reason: " + file.getFileName().toStdString()
                    + " (" + enginelab::describe(decoded.error).toStdString() + ")");
        require(decoded.samples.getNumSamples() == 0, "a refused file hands over no samples");
        require(!room.setImpulseResponse(decoded), "the room refuses a refused file");
        require(enginelab::describe(decoded.error).isNotEmpty(), "every refusal has a sentence");
    }
    // The room that was loaded is still the one heard.
    Noise noise;
    (void)listen(room, 4, noise);
    require(room.currentImpulseLength() == 101, "a refused file leaves the loaded room in place");
    const auto heard = listen(room, 50, noise);
    require(worstError(heard.inLeft, heard.outLeft, 100, 1.0F) < 1.0e-5F, "and it still sounds the same");
    (void)folder.deleteRecursively();
}

void checkLiveChangesNeitherClickNorAllocate() {
    ListeningRoom room;
    room.prepare(rate, block);
    room.setEnabled(true);
    // Responses built before the run; the loader thread only copies them in.
    std::vector<ListeningRoomImpulse> rooms;
    rooms.push_back(impulse({ delta(0) }));
    rooms.push_back(impulse({ delta(37) }));
    rooms.push_back(impulse({ delta(240), delta(5) }));
    std::vector<float> decay(9'600);
    Noise shape;
    for (std::size_t index = 0; index < decay.size(); ++index)
        decay[index] = shape.next() * std::exp(-static_cast<float>(index) / 1'500.0F);
    rooms.push_back(impulse({ decay }));
    require(room.setImpulseResponse(rooms[0]), "the first room loads");
    settle(room, 1);

    // The counter sees an allocation on this thread (or the check below proves nothing).
    countingAllocations = true;
    auto probe = std::make_unique<int>(39);
    countingAllocations = false;
    require(audioThreadAllocations.exchange(0) == 1 && *probe == 39, "the allocation counter counts");

    std::atomic<bool> stop { false };
    std::atomic<int> loads { 0 };
    std::thread loader([&] {
        std::size_t next = 1;
        while (!stop.load()) {
            (void)room.setImpulseResponse(rooms[next++ % rooms.size()]);
            loads.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
    });

    // A 110 Hz tone at -6 dBFS: the loudest step a crossfade between two
    // delays (or the room's onset) can make is a few times the tone's own.
    const auto toneStep = 0.5F * 2.0F * std::numbers::pi_v<float> * 110.0F / static_cast<float>(rate);
    std::vector<float> left(block), right(block);
    float previousLeft = 0.0F;
    float worstStep = 0.0F;
    float loudest = 0.0F;
    bool finite = true;
    long sampleIndex = 0;
    // At least 3 s of sound, and on until the loader has changed the room
    // 20 times: Windows' sleeps round up to its timer, Linux's do not (the
    // 3 s ran in 0.4 s there, under 20 changes).
    const auto blocks = static_cast<int>(3.0 * rate) / block;
    for (int index = 0; index < blocks || (loads.load() < 20 && index < 100 * blocks); ++index) {
        // On and off now and then, mid-change.
        if (index % 97 == 50) room.setEnabled(!room.enabled());
        for (int sample = 0; sample < block; ++sample, ++sampleIndex) {
            const auto value = 0.5F * std::sin(2.0F * std::numbers::pi_v<float> * 110.0F
                * static_cast<float>(sampleIndex) / static_cast<float>(rate));
            left[static_cast<std::size_t>(sample)] = value;
            right[static_cast<std::size_t>(sample)] = value;
        }
        countingAllocations = true;
        room.process(left.data(), right.data(), block);
        countingAllocations = false;
        for (const auto value : left) {
            finite = finite && std::isfinite(value);
            loudest = std::max(loudest, std::abs(value));
            worstStep = std::max(worstStep, std::abs(value - previousLeft));
            previousLeft = value;
        }
        // Real time: the loader runs beside a callback that waits for the next.
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    stop.store(true);
    loader.join();
    require(loads.load() >= 20, "the room changed many times while playing");
    require(audioThreadAllocations.load() == 0,
            "no allocation on the audio thread: " + std::to_string(audioThreadAllocations.load()));
    require(finite, "every sample is finite");
    // The decaying-noise room is not a delay: its onset is the tone through a
    // noise filter, bounded by the response's unit energy and its peak.
    require(loudest < 2.0F, "the level stays bounded: " + std::to_string(loudest));
    require(worstStep < 30.0F * toneStep, "no click: worst step " + std::to_string(worstStep)
                + " against the tone's " + std::to_string(toneStep));
}

} // namespace

int main() {
    // JUCE's convolution loads on a message-queue thread of its own; no
    // message manager is needed.
    checkOffIsBitIdentical();
    checkDeltaIsAWire();
    checkDelayedDelta();
    checkInvalidFilesAreRefused();
    checkLiveChangesNeitherClickNorAllocate();
    std::cout << "ListeningRoom tests passed\n";
    return 0;
}

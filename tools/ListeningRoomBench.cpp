// The listening room's own cost on the audio thread: ListeningRoom::process()
// timed block by block on a noise signal, for a given response, block size and
// convolution head. Prints the mean, the 99th percentile and the maximum, in
// microseconds and as a share of the block's real-time budget. Not a gate:
// compare variants run interleaved on an idle machine (CLAUDE.md).
//
//   EngineLabListeningRoomBench --room room.wav [--rate 48000] [--block 256]
//       [--head 4096] [--seconds 20]

#include <enginelab/audio/ListeningRoom.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

int main(int argc, char** argv) {
    std::string roomPath;
    double rate = 48'000.0;
    int block = 256;
    int head = enginelab::ListeningRoom::defaultHeadSamples;
    double seconds = 20.0;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--room" && index + 1 < argc) roomPath = argv[++index];
        else if (argument == "--rate" && index + 1 < argc) rate = std::stod(argv[++index]);
        else if (argument == "--block" && index + 1 < argc) block = std::stoi(argv[++index]);
        else if (argument == "--head" && index + 1 < argc) head = std::stoi(argv[++index]);
        else if (argument == "--seconds" && index + 1 < argc) seconds = std::stod(argv[++index]);
        else {
            std::cerr << "usage: --room <wav> [--rate HZ] [--block N] [--head N] [--seconds S]\n";
            return 2;
        }
    }
    if (roomPath.empty() || block < 16 || !(rate > 0.0)) {
        std::cerr << "--room is required; --block at least 16\n";
        return 2;
    }
    const auto impulse = enginelab::ListeningRoom::decode(juce::File(juce::String::fromUTF8(roomPath.c_str())));
    if (!impulse.ok()) {
        std::cerr << "room refused: " << enginelab::describe(impulse.error) << '\n';
        return 1;
    }
    enginelab::ListeningRoom room(head);
    (void)room.setImpulseResponse(impulse);
    room.prepare(rate, block);
    room.setEnabled(true);

    std::vector<float> left(static_cast<std::size_t>(block)), right(left.size());
    std::uint32_t state = 39U;
    const auto fill = [&] {
        for (std::size_t index = 0; index < left.size(); ++index) {
            state = state * 1'664'525U + 1'013'904'223U;
            left[index] = static_cast<float>(state >> 8U) / static_cast<float>(1U << 24U) - 0.5F;
            right[index] = -left[index];
        }
    };
    // Settle: the response installed, the mix ramp over.
    for (int index = 0; index < static_cast<int>(rate) / block; ++index) {
        fill();
        room.process(left.data(), right.data(), block);
    }
    const auto blocks = static_cast<int>(seconds * rate / block);
    std::vector<double> micros;
    micros.reserve(static_cast<std::size_t>(blocks));
    using Clock = std::chrono::steady_clock;
    for (int index = 0; index < blocks; ++index) {
        fill();
        const auto start = Clock::now();
        room.process(left.data(), right.data(), block);
        micros.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count());
    }
    double sum = 0.0;
    for (const auto value : micros) sum += value;
    const auto mean = sum / static_cast<double>(micros.size());
    std::sort(micros.begin(), micros.end());
    const auto p99 = micros[static_cast<std::size_t>(0.99 * static_cast<double>(micros.size() - 1))];
    const auto worst = micros.back();
    const auto budget = 1.0e6 * block / rate;
    std::cout << "room " << impulse.samples.getNumSamples() << " samples x " << impulse.samples.getNumChannels()
              << " ch, block " << block << ", head " << head << ", JUCE length " << room.currentImpulseLength()
              << ": mean " << mean << " us (" << 100.0 * mean / budget << " %), p99 " << p99 << " us ("
              << 100.0 * p99 / budget << " %), max " << worst << " us (" << 100.0 * worst / budget << " %)\n";
    return 0;
}

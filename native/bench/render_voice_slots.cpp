// Host-only synthetic fixtures; timing is scoped to the real audio callback renderer.
#include "audio_renderer.h"
#include "skotel/sample_assets.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace skotel;

// Keep one sample in the last voice slot after all earlier slots have emptied,
// then test a generation change that moves its replacement back into slot zero.
static int lifecycle() {
    auto queue = std::make_unique<SpscEventQueue<ScheduledEvent, kEventQueueCapacity>>();
    AudioState state;
    AudioRenderer renderer(state, *queue);
    state.playing.store(true);
    PreparedSample sample("diagnostic", {}, 2, {0.5F, -0.25F, 0.5F, -0.25F});
    SampleSlot slot;
    for (std::size_t i = 0; i < kMaxVoices; ++i) {
        ScheduledEvent e{};
        e.generation = 1;
        e.frequency = 100 + i;
        e.gain = 0.1F;
        e.end_frame = 1;
        if (i + 1 == kMaxVoices) {
            if (!slot.retain()) return 10;
            e.sample = &sample;
            e.sample_slot = &slot;
            e.sample_loop = true;
            e.sample_attack_frames = e.sample_decay_frames = 0.0;
            e.end_frame = e.sample_hold_end_frame = 10000;
        }
        if (!queue->push(e)) return 11;
    }
    std::array<float, 128 * kAudioChannels> out{};
    renderer.render(out.data(), 128);
    renderer.render(out.data(), 128);
    for (std::size_t i = 0; i < out.size(); i += 2) {
        if (out[i] != 0.05F || out[i + 1] != -0.025F) return 12;
    }
    if (slot.live_uses() != 1) return 13;
    state.playing.store(false);
    renderer.render(out.data(), 128);
    if (state.rendered_frames.load() != 256 ||
        std::any_of(out.begin(), out.end(), [](float x) { return x != 0; })) return 14;
    state.generation.store(2);
    ScheduledEvent replacement{};
    replacement.generation = 2;
    replacement.begin_frame = 256;
    replacement.end_frame = 1024;
    replacement.frequency = 300;
    replacement.waveform = Waveform::Square;
    replacement.gain = 0.25F;
    if (!queue->push(replacement)) return 15;
    state.playing.store(true);
    renderer.render(out.data(), 128);
    if (slot.live_uses() != 0 || out[2] != out[3] || out[2] == 0) return 16;
    renderer.reset_after_callback_stop();
    renderer.render(out.data(), 128);
    if (std::any_of(out.begin(), out.end(), [](float x) { return x != 0; })) return 17;
    std::cout << "PASS: highest live slot, sample pin release, pause, generation switch, reset\n";
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "lifecycle") return lifecycle();
    const int voices = argc > 1 ? std::atoi(argv[1]) : 1;
    const bool fingerprint = argc > 2 && std::string(argv[2]) == "fingerprint";
    if (voices < 0 || voices > 257) return 2;
    constexpr int block = 192;
    constexpr int blocks = 250;
    constexpr int frames = block * blocks;
    auto queue = std::make_unique<SpscEventQueue<ScheduledEvent, kEventQueueCapacity>>();
    AudioState state;
    AudioRenderer renderer(state, *queue);
    std::vector<double> elapsed;
    std::array<float, block * kAudioChannels> samples{};
    std::uint64_t hash = UINT64_C(14695981039346656037);
    for (int trial = 0; trial < (fingerprint ? 1 : 8); ++trial) {
        renderer.reset_after_callback_stop();
        state.rendered_frames.store(0);
        state.playing.store(true);
        for (int i = 0; i < voices; ++i) {
            ScheduledEvent event{};
            event.generation = state.generation.load();
            event.frequency = 200 + i;
            event.gain = 0.004F;
            event.begin_frame = fingerprint ? i / 3 : 0;
            // Unequal lifetimes cover holes, retiring tails and shrinking active bounds.
            event.end_frame = fingerprint ? frames / 2 + (i % 4) * 131 : frames;
            if (!queue->push(event)) return 3;
        }
        const auto start = std::chrono::steady_clock::now();
        for (int b = 0; b < blocks; ++b) {
            renderer.render(samples.data(), block);
            if (fingerprint) {
                for (float s : samples) {
                    std::uint32_t bits;
                    std::memcpy(&bits, &s, sizeof(bits));
                    hash = (hash ^ bits) * UINT64_C(1099511628211);
                }
            }
        }
        const auto end = std::chrono::steady_clock::now();
        if (state.rendered_frames.load() != frames || state.voice_overflows.load() != 0) return 4;
        if (trial) elapsed.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }
    if (fingerprint) std::cout << hash << '\n';
    else {
        std::sort(elapsed.begin(), elapsed.end());
        std::cout << elapsed[elapsed.size()/2] << '\n';
    }
}
